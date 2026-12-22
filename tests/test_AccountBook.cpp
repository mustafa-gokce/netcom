#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <numeric>
#include <random>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/ledger/include/AccountBook.h"
#include "../apps/ledger/include/LedgerSettings.h"

using namespace netcom;

class TestAccountBook
{
public:
    /*
     * Account book test fixture.
     */
    TestAccountBook()
        : holdKey(LedgerDefinitions::HOLD_KEY_SIZE, 0x11)
        , otherHoldKey(LedgerDefinitions::HOLD_KEY_SIZE, 0x22)
    {
        // initialize the book with alice and bob that hold 10000 and 500 euros in cents
        AccountBook::BookEntry bookEntry;
        REQUIRE(book.openAccount("alice", "alice-user", Money::Money(10000, "EUR"), bookEntry)
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        REQUIRE(book.openAccount("bob", "bob-user", Money::Money(500, "EUR"), bookEntry)
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    }
    ~TestAccountBook() = default;

    /*
     * Get the whole state of a book as text, so a test sees whether an operation changed anything.
     */
    [[nodiscard]] static std::string getSnapshot(const AccountBook::AccountBook &accountBook)
    {
        // write every account
        std::string snapshot;
        const std::vector<AccountBook::AccountState> accountStates = accountBook.getAccountStates();
        std::for_each(accountStates.cbegin(),
                      accountStates.cend(),
                      [&snapshot](const AccountBook::AccountState &accountState) {
                          snapshot += accountState.accountName + "|" + accountState.currencyCode
                                      + "|" + std::to_string(accountState.balance) + "|"
                                      + std::to_string(accountState.heldAmount) + "|"
                                      + accountState.ownerName + ";";
                      });

        // write every hold
        const std::vector<AccountBook::HoldState> holdStates = accountBook.getHoldStates();
        std::for_each(holdStates.cbegin(),
                      holdStates.cend(),
                      [&snapshot](const AccountBook::HoldState &holdState) {
                          snapshot += "hold|" + std::to_string(holdState.holdKey.front()) + "|"
                                      + holdState.accountName + "|"
                                      + std::to_string(holdState.amount) + ";";
                      });
        return snapshot;
    }

    /*
     * Get the balance of an account of a book, the test fails for an unknown account.
     */
    [[nodiscard]] static int64_t getBalance(const AccountBook::AccountBook &accountBook,
                                            const std::string &name)
    {
        // account must be in the book
        AccountBook::AccountState accountState;
        REQUIRE(accountBook.getAccountState(name, accountState));
        return accountState.balance;
    }

    /*
     * Get the sum of the postings of an entry.
     */
    [[nodiscard]] static int64_t getPostingSum(const AccountBook::BookEntry &bookEntry)
    {
        // add every amount
        return std::accumulate(bookEntry.postings.cbegin(),
                               bookEntry.postings.cend(),
                               static_cast<int64_t>(0),
                               [](const int64_t sum, const AccountBook::Posting &posting) {
                                   return sum + posting.amount;
                               });
    }

    /*
     * Get the state of an account for a book that loads it, the kind comes from the name.
     */
    [[nodiscard]] static AccountBook::AccountState getAccount(const std::string &name,
                                                              const std::string &currencyCode,
                                                              const int64_t balance)
    {
        // fill the state without a held amount
        AccountBook::AccountState accountState;
        accountState.accountName = name;
        accountState.currencyCode = currencyCode;
        accountState.balance = balance;
        return accountState;
    }

    /*
     * Get a posting of an amount to an account.
     */
    [[nodiscard]] static AccountBook::Posting getPosting(const std::string &name,
                                                         const int64_t amount)
    {
        // fill the posting
        AccountBook::Posting posting;
        posting.accountName = name;
        posting.amount = amount;
        return posting;
    }

    // delete copy and move operators
    TestAccountBook(const TestAccountBook &other) = delete;
    TestAccountBook &operator=(const TestAccountBook &other) = delete;
    TestAccountBook(TestAccountBook &&other) noexcept = delete;
    TestAccountBook &operator=(TestAccountBook &&other) noexcept = delete;

protected:
    AccountBook::AccountBook book;           // book with alice and bob
    const std::vector<uint8_t> holdKey;      // key of a hold
    const std::vector<uint8_t> otherHoldKey; // key of another hold
};

TEST_CASE_METHOD(TestAccountBook,
                 "Customer account names follow the naming rule",
                 "[AccountBook][testAccountName]")
{
    // names that follow the rule
    const std::vector<std::string> validNames
        = {"a", "0", "alice", "alice_1", "bob-2", "9lives", std::string(32, 'x')};
    for (size_t index = 0; index < validNames.size(); ++index) {
        CAPTURE(validNames.at(index));
        REQUIRE(AccountBook::getAccountNameValid(validNames.at(index)));
        REQUIRE(AccountBook::getAccountKindType(validNames.at(index))
                == LedgerDefinitions::AccountKindType::CUSTOMER);
    }

    // names that break it
    const std::vector<std::string> invalidNames = {"",
                                                   "Alice",
                                                   std::string("_alice"),
                                                   std::string("-alice"),
                                                   std::string("al ice"),
                                                   std::string("alice!"),
                                                   std::string("al.ce"),
                                                   "@external:EUR",
                                                   std::string(33, 'x'),
                                                   std::string("al\0ce", 5)};
    for (size_t index = 0; index < invalidNames.size(); ++index) {
        CAPTURE(invalidNames.at(index));
        REQUIRE_FALSE(AccountBook::getAccountNameValid(invalidNames.at(index)));
    }
}

TEST_CASE_METHOD(TestAccountBook,
                 "System account names carry a currency code",
                 "[AccountBook][testSystemAccountName]")
{
    // names of the system accounts
    REQUIRE(AccountBook::getExternalAccountName("EUR") == "@external:EUR");
    REQUIRE(AccountBook::getClearingAccountName("USD") == "@clearing:USD");
    REQUIRE(AccountBook::getAccountKindType("@external:EUR")
            == LedgerDefinitions::AccountKindType::EXTERNAL);
    REQUIRE(AccountBook::getAccountKindType("@clearing:JPY")
            == LedgerDefinitions::AccountKindType::CLEARING);

    // other names with an at sign are not accounts
    const std::vector<std::string> unknownNames = {"@external:",
                                                   "@external:eur",
                                                   "@external:EURO",
                                                   "@clearing:EU",
                                                   "@other:EUR",
                                                   "@",
                                                   "external:EUR"};
    for (size_t index = 0; index < unknownNames.size(); ++index) {
        CAPTURE(unknownNames.at(index));
        REQUIRE(AccountBook::getAccountKindType(unknownNames.at(index))
                == LedgerDefinitions::AccountKindType::UNKNOWN);
    }
}

TEST_CASE_METHOD(TestAccountBook,
                 "Opening an account posts the opening amount from outside",
                 "[AccountBook][testOpenAccount]")
{
    // fixture opened alice with 10000 against the external account
    AccountBook::AccountState alice;
    REQUIRE(book.getAccountState("alice", alice));
    REQUIRE(alice.balance == 10000);
    REQUIRE(alice.heldAmount == 0);
    REQUIRE(alice.currencyCode == "EUR");
    REQUIRE(alice.ownerName == "alice-user");
    REQUIRE(alice.accountKindType == LedgerDefinitions::AccountKindType::CUSTOMER);
    REQUIRE(getBalance(book, "@external:EUR") == -10500);

    // opening entry names both accounts and sums to zero
    AccountBook::BookEntry bookEntry;
    REQUIRE(book.openAccount("carol", "carol-user", Money::Money(2500, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(bookEntry.entryKindType == LedgerDefinitions::EntryKindType::OPEN);
    REQUIRE(bookEntry.accountName == "carol");
    REQUIRE(bookEntry.currencyCode == "EUR");
    REQUIRE(bookEntry.amount == 2500);
    REQUIRE(bookEntry.holdKey.empty());
    REQUIRE(bookEntry.postings.size() == static_cast<size_t>(2));
    REQUIRE(bookEntry.postings.at(0).accountName == "@external:EUR");
    REQUIRE(bookEntry.postings.at(0).amount == -2500);
    REQUIRE(bookEntry.postings.at(1).accountName == "carol");
    REQUIRE(bookEntry.postings.at(1).amount == 2500);
    REQUIRE(getPostingSum(bookEntry) == 0);
    REQUIRE(book.getConserved());

    // opening amount may be zero
    REQUIRE(book.openAccount("dave", "dave-user", Money::Money(0, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getBalance(book, "dave") == 0);
    REQUIRE(getPostingSum(bookEntry) == 0);
}

TEST_CASE_METHOD(TestAccountBook,
                 "Opening an account refuses bad input and leaves the book untouched",
                 "[AccountBook][testOpenAccountRefused]")
{
    // every refusal and its status
    const std::string before = getSnapshot(book);
    AccountBook::BookEntry bookEntry;
    REQUIRE(book.openAccount("alice", "x", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCOUNT_EXISTS);
    REQUIRE(book.openAccount("Carol", "x", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME);
    REQUIRE(book.openAccount("@clearing:EUR", "x", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME);
    REQUIRE(book.openAccount("carol", "x", Money::Money(-1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(book.openAccount("carol",
                             std::string("x"),
                             Money::Money(LedgerSettings::MAXIMUM_AMOUNT + 1, "EUR"),
                             bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(book.openAccount("carol", "x", Money::Money(1, "XYZ"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_CURRENCY);
    REQUIRE(book.openAccount("carol", "x", Money::Money(), bookEntry)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_CURRENCY);
    REQUIRE(getSnapshot(book) == before);
    REQUIRE(bookEntry.entryKindType == LedgerDefinitions::EntryKindType::UNKNOWN);

    // the largest amount is allowed
    REQUIRE(book.openAccount("carol",
                             std::string("x"),
                             Money::Money(LedgerSettings::MAXIMUM_AMOUNT, "EUR"),
                             bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
}

TEST_CASE_METHOD(TestAccountBook,
                 "A deposit moves money from the external account",
                 "[AccountBook][testDeposit]")
{
    // deposit posts external to account
    AccountBook::BookEntry bookEntry;
    REQUIRE(book.deposit("bob", Money::Money(250, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(bookEntry.entryKindType == LedgerDefinitions::EntryKindType::DEPOSIT);
    REQUIRE(bookEntry.accountName == "bob");
    REQUIRE(bookEntry.amount == 250);
    REQUIRE(bookEntry.postings.size() == static_cast<size_t>(2));
    REQUIRE(bookEntry.postings.at(0).accountName == "@external:EUR");
    REQUIRE(bookEntry.postings.at(0).amount == -250);
    REQUIRE(bookEntry.postings.at(1).accountName == "bob");
    REQUIRE(bookEntry.postings.at(1).amount == 250);
    REQUIRE(getBalance(book, "bob") == 750);
    REQUIRE(getBalance(book, "@external:EUR") == -10750);
    REQUIRE(book.getConserved());
}

TEST_CASE_METHOD(TestAccountBook,
                 "A deposit refuses bad input and leaves the book untouched",
                 "[AccountBook][testDepositRefused]")
{
    // every refusal and its status
    const std::string before = getSnapshot(book);
    AccountBook::BookEntry bookEntry;
    REQUIRE(book.deposit("carol", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(book.deposit("bob", Money::Money(1, "USD"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH);
    REQUIRE(book.deposit("bob", Money::Money(0, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(book.deposit("bob", Money::Money(-5, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(book.deposit("bob", Money::Money(LedgerSettings::MAXIMUM_AMOUNT + 1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(book.deposit("bob", Money::Money(1, "QQQ"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_CURRENCY);
    REQUIRE(book.deposit("@external:EUR", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME);
    REQUIRE(book.deposit("", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME);
    REQUIRE(getSnapshot(book) == before);
}

TEST_CASE_METHOD(TestAccountBook,
                 "A deposit that overflows the target balance is refused before any change",
                 "[AccountBook][testDepositOverflow]")
{
    // fill carol until the next deposit would leave the 64-bit range
    AccountBook::AccountBook largeBook;
    const AccountBook::AccountState carol = getAccount("carol",
                                                       "EUR",
                                                       std::numeric_limits<int64_t>::max() - 10);
    REQUIRE(largeBook.addAccount(carol));
    const std::string before = getSnapshot(largeBook);

    // the posting to the target would overflow, so nothing changes, not even the external account
    AccountBook::BookEntry bookEntry;
    REQUIRE(largeBook.deposit("carol", Money::Money(11, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::AMOUNT_OVERFLOW);
    REQUIRE(getSnapshot(largeBook) == before);
    REQUIRE(largeBook.deposit("carol", Money::Money(10, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getBalance(largeBook, "carol") == std::numeric_limits<int64_t>::max());
}

TEST_CASE_METHOD(TestAccountBook,
                 "A withdrawal never takes more than the available balance",
                 "[AccountBook][testWithdraw]")
{
    // withdrawal posts account to external
    AccountBook::BookEntry bookEntry;
    REQUIRE(book.withdraw("alice", Money::Money(4000, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(bookEntry.entryKindType == LedgerDefinitions::EntryKindType::WITHDRAWAL);
    REQUIRE(bookEntry.postings.at(0).accountName == "alice");
    REQUIRE(bookEntry.postings.at(0).amount == -4000);
    REQUIRE(bookEntry.postings.at(1).accountName == "@external:EUR");
    REQUIRE(bookEntry.postings.at(1).amount == 4000);
    REQUIRE(getBalance(book, "alice") == 6000);
    REQUIRE(getBalance(book, "@external:EUR") == -6500);

    // the whole balance may go, one cent more may not
    const std::string before = getSnapshot(book);
    REQUIRE(book.withdraw("alice", Money::Money(6001, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);
    REQUIRE(getSnapshot(book) == before);
    REQUIRE(book.withdraw("alice", Money::Money(6000, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getBalance(book, "alice") == 0);
    REQUIRE(book.getConserved());

    // other refusals
    REQUIRE(book.withdraw("nobody", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(book.withdraw("bob", Money::Money(1, "GBP"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH);
    REQUIRE(book.withdraw("bob", Money::Money(0, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
}

TEST_CASE_METHOD(TestAccountBook,
                 "A withdrawal that overflows the external account is refused",
                 "[AccountBook][testWithdrawOverflow]")
{
    // external account is already at the limit
    AccountBook::AccountBook largeBook;
    const AccountBook::AccountState carol = getAccount("carol", "EUR", 100);
    REQUIRE(largeBook.addAccount(carol));
    const AccountBook::AccountState external = getAccount("@external:EUR",
                                                          "EUR",
                                                          std::numeric_limits<int64_t>::max() - 5);
    REQUIRE(largeBook.addAccount(external));
    const std::string before = getSnapshot(largeBook);

    // refused whole
    AccountBook::BookEntry bookEntry;
    REQUIRE(largeBook.withdraw("carol", Money::Money(6, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::AMOUNT_OVERFLOW);
    REQUIRE(getSnapshot(largeBook) == before);
}

TEST_CASE_METHOD(TestAccountBook,
                 "A transfer posts from one account to the other",
                 "[AccountBook][testTransfer]")
{
    // transfer posts from to
    AccountBook::BookEntry bookEntry;
    REQUIRE(book.transfer("alice", "bob", Money::Money(2500, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(bookEntry.entryKindType == LedgerDefinitions::EntryKindType::TRANSFER);
    REQUIRE(bookEntry.accountName == "alice");
    REQUIRE(bookEntry.postings.size() == static_cast<size_t>(2));
    REQUIRE(bookEntry.postings.at(0).accountName == "alice");
    REQUIRE(bookEntry.postings.at(0).amount == -2500);
    REQUIRE(bookEntry.postings.at(1).accountName == "bob");
    REQUIRE(bookEntry.postings.at(1).amount == 2500);
    REQUIRE(getBalance(book, "alice") == 7500);
    REQUIRE(getBalance(book, "bob") == 3000);
    REQUIRE(getBalance(book, "@external:EUR") == -10500);
    REQUIRE(book.getConserved());
}

TEST_CASE_METHOD(TestAccountBook,
                 "A transfer refuses bad input and leaves the book untouched",
                 "[AccountBook][testTransferRefused]")
{
    // every refusal and its status
    const AccountBook::AccountState dollars = getAccount("usd", "USD", 100);
    REQUIRE(book.addAccount(dollars));
    const std::string before = getSnapshot(book);
    AccountBook::BookEntry bookEntry;
    REQUIRE(book.transfer("alice", "alice", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::SAME_ACCOUNT);
    REQUIRE(book.transfer("alice", "carol", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(book.transfer("carol", "alice", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(book.transfer("alice", "usd", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH);
    REQUIRE(book.transfer("usd", "alice", Money::Money(1, "USD"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH);
    REQUIRE(book.transfer("alice", "bob", Money::Money(10001, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);
    REQUIRE(book.transfer("alice", "bob", Money::Money(0, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(book.transfer("alice", "bob", Money::Money(-1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(book.transfer("alice", "@clearing:EUR", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME);
    REQUIRE(book.transfer("@external:EUR", "bob", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME);
    REQUIRE(getSnapshot(book) == before);
}

TEST_CASE_METHOD(TestAccountBook,
                 "A transfer that overflows the target balance is refused before any change",
                 "[AccountBook][testTransferOverflow]")
{
    // bob is at the limit
    AccountBook::AccountBook largeBook;
    const AccountBook::AccountState alice = getAccount("alice", "EUR", 1000);
    REQUIRE(largeBook.addAccount(alice));
    AccountBook::AccountState bob = alice;
    bob.accountName = "bob";
    bob.balance = std::numeric_limits<int64_t>::max() - 99;
    REQUIRE(largeBook.addAccount(bob));
    const std::string before = getSnapshot(largeBook);

    // 100 cents would overflow, 99 reach the limit
    AccountBook::BookEntry bookEntry;
    REQUIRE(largeBook.transfer("alice", "bob", Money::Money(100, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::AMOUNT_OVERFLOW);
    REQUIRE(getSnapshot(largeBook) == before);
    REQUIRE(largeBook.transfer("alice", "bob", Money::Money(99, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getBalance(largeBook, "bob") == std::numeric_limits<int64_t>::max());
    REQUIRE(getBalance(largeBook, "alice") == 901);
}

TEST_CASE_METHOD(TestAccountBook,
                 "Held money is not available but stays in the balance",
                 "[AccountBook][testHold]")
{
    // hold has no postings, only a held amount and a hold state
    AccountBook::BookEntry bookEntry;
    REQUIRE(book.hold(holdKey, "alice", Money::Money(6000, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(bookEntry.entryKindType == LedgerDefinitions::EntryKindType::HOLD);
    REQUIRE(bookEntry.accountName == "alice");
    REQUIRE(bookEntry.holdKey == holdKey);
    REQUIRE(bookEntry.amount == 6000);
    REQUIRE(bookEntry.postings.empty());
    AccountBook::AccountState alice;
    REQUIRE(book.getAccountState("alice", alice));
    REQUIRE(alice.balance == 10000);
    REQUIRE(alice.heldAmount == 6000);
    AccountBook::HoldState holdState;
    REQUIRE(book.getHoldState(holdKey, holdState));
    REQUIRE(holdState.accountName == "alice");
    REQUIRE(holdState.currencyCode == "EUR");
    REQUIRE(holdState.amount == 6000);
    REQUIRE(book.getHoldStates().size() == static_cast<size_t>(1));

    // available is 4000 for a withdrawal, a transfer and another hold
    const std::string before = getSnapshot(book);
    REQUIRE(book.withdraw("alice", Money::Money(4001, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);
    REQUIRE(book.transfer("alice", "bob", Money::Money(4001, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);
    REQUIRE(book.hold(otherHoldKey, "alice", Money::Money(4001, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);
    REQUIRE(getSnapshot(book) == before);
    REQUIRE(book.transfer("alice", "bob", Money::Money(4000, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(book.getConserved());
}

TEST_CASE_METHOD(TestAccountBook,
                 "A hold refuses bad input and leaves the book untouched",
                 "[AccountBook][testHoldRefused]")
{
    // every refusal and its status
    AccountBook::BookEntry bookEntry;
    REQUIRE(book.hold(holdKey, "alice", Money::Money(100, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    const std::string before = getSnapshot(book);
    REQUIRE(book.hold(holdKey, "bob", Money::Money(100, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST);
    REQUIRE(book.hold(std::vector<uint8_t>(), "bob", Money::Money(100, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_REQUEST);
    REQUIRE(book.hold(otherHoldKey, "carol", Money::Money(100, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(book.hold(otherHoldKey, "bob", Money::Money(100, "USD"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH);
    REQUIRE(book.hold(otherHoldKey, "bob", Money::Money(0, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(book.hold(otherHoldKey, "Bob", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME);
    REQUIRE(getSnapshot(book) == before);
}

TEST_CASE_METHOD(TestAccountBook,
                 "Settling a hold moves the held money to the clearing account",
                 "[AccountBook][testSettle]")
{
    // hold then settle
    AccountBook::BookEntry bookEntry;
    REQUIRE(book.hold(holdKey, "alice", Money::Money(3000, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(book.settle(holdKey, bookEntry) == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(bookEntry.entryKindType == LedgerDefinitions::EntryKindType::SETTLE);
    REQUIRE(bookEntry.accountName == "alice");
    REQUIRE(bookEntry.amount == 3000);
    REQUIRE(bookEntry.holdKey == holdKey);
    REQUIRE(bookEntry.postings.size() == static_cast<size_t>(2));
    REQUIRE(bookEntry.postings.at(0).accountName == "alice");
    REQUIRE(bookEntry.postings.at(0).amount == -3000);
    REQUIRE(bookEntry.postings.at(1).accountName == "@clearing:EUR");
    REQUIRE(bookEntry.postings.at(1).amount == 3000);

    // hold is gone, the balance dropped and nothing is held
    AccountBook::AccountState alice;
    REQUIRE(book.getAccountState("alice", alice));
    REQUIRE(alice.balance == 7000);
    REQUIRE(alice.heldAmount == 0);
    AccountBook::HoldState holdState;
    REQUIRE_FALSE(book.getHoldState(holdKey, holdState));
    REQUIRE(book.getHoldStates().empty());
    REQUIRE(getBalance(book, "@clearing:EUR") == 3000);
    REQUIRE(book.getCurrencyTotals().at("EUR") == 3000 + 7000 + 500 - 10500);
    REQUIRE(book.getConserved());

    // a second settlement finds no hold
    const std::string before = getSnapshot(book);
    REQUIRE(book.settle(holdKey, bookEntry) == LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND);
    REQUIRE(getSnapshot(book) == before);
}

TEST_CASE_METHOD(TestAccountBook,
                 "Releasing a hold makes the money available again",
                 "[AccountBook][testRelease]")
{
    // hold then release
    AccountBook::BookEntry bookEntry;
    REQUIRE(book.hold(holdKey, "bob", Money::Money(500, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(book.withdraw("bob", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);
    REQUIRE(book.release(holdKey, bookEntry) == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(bookEntry.entryKindType == LedgerDefinitions::EntryKindType::RELEASE);
    REQUIRE(bookEntry.accountName == "bob");
    REQUIRE(bookEntry.amount == 500);
    REQUIRE(bookEntry.postings.empty());
    AccountBook::AccountState bob;
    REQUIRE(book.getAccountState("bob", bob));
    REQUIRE(bob.balance == 500);
    REQUIRE(bob.heldAmount == 0);
    REQUIRE(book.withdraw("bob", Money::Money(500, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);

    // a second release finds no hold
    REQUIRE(book.release(holdKey, bookEntry) == LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND);
}

TEST_CASE_METHOD(TestAccountBook,
                 "The clearing accounts of two shards sum to zero after a settled saga",
                 "[AccountBook][testSaga]")
{
    // source shard holds and settles, target shard credits
    AccountBook::AccountBook targetBook;
    AccountBook::BookEntry bookEntry;
    REQUIRE(targetBook.openAccount("zoe", "zoe-user", Money::Money(0, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(book.hold(holdKey, "alice", Money::Money(1234, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(targetBook.credit(holdKey, "zoe", Money::Money(1234, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(bookEntry.entryKindType == LedgerDefinitions::EntryKindType::CREDIT);
    REQUIRE(bookEntry.accountName == "zoe");
    REQUIRE(bookEntry.holdKey == holdKey);
    REQUIRE(bookEntry.postings.at(0).accountName == "@clearing:EUR");
    REQUIRE(bookEntry.postings.at(0).amount == -1234);
    REQUIRE(bookEntry.postings.at(1).accountName == "zoe");
    REQUIRE(book.settle(holdKey, bookEntry) == LedgerDefinitions::LedgerStatusType::ACCEPTED);

    // clearing accounts cancel, both shards are conserved
    REQUIRE(getBalance(book, "@clearing:EUR") + getBalance(targetBook, "@clearing:EUR") == 0);
    REQUIRE(getBalance(targetBook, "zoe") == 1234);
    REQUIRE(getBalance(targetBook, "@clearing:EUR") == -1234);
    REQUIRE(book.getConserved());
    REQUIRE(targetBook.getConserved());
}

TEST_CASE_METHOD(TestAccountBook,
                 "A credit refuses bad input and leaves the book untouched",
                 "[AccountBook][testCreditRefused]")
{
    // every refusal and its status
    const std::string before = getSnapshot(book);
    AccountBook::BookEntry bookEntry;
    REQUIRE(book.credit(holdKey, "carol", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(book.credit(holdKey, "bob", Money::Money(1, "USD"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH);
    REQUIRE(book.credit(holdKey, "bob", Money::Money(0, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(book.credit(std::vector<uint8_t>(), "bob", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_REQUEST);
    REQUIRE(book.credit(holdKey, "Bob", Money::Money(1, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME);
    REQUIRE(getSnapshot(book) == before);
}

TEST_CASE_METHOD(TestAccountBook,
                 "A settlement that overflows the clearing account is refused",
                 "[AccountBook][testSettleOverflow]")
{
    // clearing account is at the limit
    const AccountBook::AccountState clearing = getAccount("@clearing:EUR",
                                                          "EUR",
                                                          std::numeric_limits<int64_t>::max() - 10);
    REQUIRE(book.addAccount(clearing));
    AccountBook::BookEntry bookEntry;
    REQUIRE(book.hold(holdKey, "alice", Money::Money(11, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    const std::string before = getSnapshot(book);
    REQUIRE(book.settle(holdKey, bookEntry) == LedgerDefinitions::LedgerStatusType::AMOUNT_OVERFLOW);
    REQUIRE(getSnapshot(book) == before);

    // the hold stays open and can be released
    REQUIRE(book.release(holdKey, bookEntry) == LedgerDefinitions::LedgerStatusType::ACCEPTED);
}

TEST_CASE_METHOD(TestAccountBook,
                 "Accounts and holds of a database are added with checks",
                 "[AccountBook][testAddAccountAndHold]")
{
    // known and invalid accounts are refused
    AccountBook::AccountBook emptyBook;
    AccountBook::AccountState carol = getAccount("carol", "EUR", 100);
    carol.heldAmount = 60;
    REQUIRE(emptyBook.addAccount(carol));
    REQUIRE_FALSE(emptyBook.addAccount(carol));
    AccountBook::AccountState state = getAccount("Carol", "EUR", 0);
    REQUIRE_FALSE(emptyBook.addAccount(state));
    state = getAccount("dave", "XYZ", 0);
    REQUIRE_FALSE(emptyBook.addAccount(state));
    state.currencyCode = "EUR";
    state.accountKindType = LedgerDefinitions::AccountKindType::CLEARING;
    REQUIRE_FALSE(emptyBook.addAccount(state));

    // a customer must cover its held amount and nobody holds below zero, a system account may be negative
    state = getAccount("dave", "EUR", -1);
    REQUIRE_FALSE(emptyBook.addAccount(state));
    state = getAccount("dave", "EUR", 10);
    state.heldAmount = 11;
    REQUIRE_FALSE(emptyBook.addAccount(state));
    state = getAccount("@clearing:EUR", "EUR", -5);
    state.heldAmount = -1;
    REQUIRE_FALSE(emptyBook.addAccount(state));
    state.heldAmount = 0;
    REQUIRE(emptyBook.addAccount(state));

    // the kind comes from the name
    AccountBook::AccountState stored;
    REQUIRE(emptyBook.getAccountState("carol", stored));
    REQUIRE(stored.accountKindType == LedgerDefinitions::AccountKindType::CUSTOMER);

    // a hold needs its account with its currency, a new key and an amount within the held amount
    AccountBook::HoldState holdState;
    holdState.holdKey = holdKey;
    holdState.accountName = "carol";
    holdState.currencyCode = "EUR";
    holdState.amount = 0;
    REQUIRE_FALSE(emptyBook.addHold(holdState));
    holdState.amount = 61;
    REQUIRE_FALSE(emptyBook.addHold(holdState));
    holdState.amount = 60;
    REQUIRE(emptyBook.addHold(holdState));
    REQUIRE_FALSE(emptyBook.addHold(holdState));
    holdState.holdKey = otherHoldKey;
    holdState.accountName = "nobody";
    REQUIRE_FALSE(emptyBook.addHold(holdState));
    holdState.accountName = "carol";
    holdState.currencyCode = "USD";
    REQUIRE_FALSE(emptyBook.addHold(holdState));
    holdState.holdKey.clear();
    holdState.currencyCode = "EUR";
    REQUIRE_FALSE(emptyBook.addHold(holdState));
}

TEST_CASE_METHOD(TestAccountBook,
                 "Applying the entries again rebuilds the same book",
                 "[AccountBook][testApplyEntry]")
{
    // run operations on the book and keep their entries
    AccountBook::AccountBook source;
    std::vector<AccountBook::BookEntry> entries;
    AccountBook::BookEntry bookEntry;
    REQUIRE(source.openAccount("alice", "u1", Money::Money(5000, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    entries.push_back(bookEntry);
    REQUIRE(source.openAccount("bob", "u2", Money::Money(0, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    entries.push_back(bookEntry);
    REQUIRE(source.deposit("bob", Money::Money(70, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    entries.push_back(bookEntry);
    REQUIRE(source.transfer("alice", "bob", Money::Money(1500, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    entries.push_back(bookEntry);
    REQUIRE(source.hold(holdKey, "alice", Money::Money(1000, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    entries.push_back(bookEntry);
    REQUIRE(source.hold(otherHoldKey, "bob", Money::Money(10, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    entries.push_back(bookEntry);
    REQUIRE(source.settle(holdKey, bookEntry) == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    entries.push_back(bookEntry);
    REQUIRE(source.release(otherHoldKey, bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    entries.push_back(bookEntry);
    REQUIRE(source.credit(holdKey, "bob", Money::Money(5, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    entries.push_back(bookEntry);
    REQUIRE(source.withdraw("bob", Money::Money(1000, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    entries.push_back(bookEntry);

    // apply them to an empty book, balances and holds agree except for the owners that entries do not carry
    AccountBook::AccountBook replayed;
    for (size_t index = 0; index < entries.size(); ++index) {
        CAPTURE(index);
        REQUIRE(replayed.applyEntry(entries.at(index))
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    }
    REQUIRE(replayed.getCurrencyTotals() == source.getCurrencyTotals());
    REQUIRE(replayed.getHoldStates().size() == source.getHoldStates().size());
    const std::vector<AccountBook::AccountState> sourceStates = source.getAccountStates();
    const std::vector<AccountBook::AccountState> replayedStates = replayed.getAccountStates();
    REQUIRE(sourceStates.size() == replayedStates.size());
    for (size_t index = 0; index < sourceStates.size(); ++index) {
        CAPTURE(sourceStates.at(index).accountName);
        REQUIRE(sourceStates.at(index).accountName == replayedStates.at(index).accountName);
        REQUIRE(sourceStates.at(index).balance == replayedStates.at(index).balance);
        REQUIRE(sourceStates.at(index).heldAmount == replayedStates.at(index).heldAmount);
    }
    REQUIRE(replayed.getConserved());
}

TEST_CASE_METHOD(TestAccountBook,
                 "Applying an entry refuses broken entries and leaves the book untouched",
                 "[AccountBook][testApplyEntryRefused]")
{
    // postings that do not sum to zero
    const std::string before = getSnapshot(book);
    AccountBook::BookEntry bookEntry;
    bookEntry.entryKindType = LedgerDefinitions::EntryKindType::TRANSFER;
    bookEntry.accountName = "alice";
    bookEntry.currencyCode = "EUR";
    bookEntry.amount = 10;
    AccountBook::Posting debit = getPosting("alice", -10);
    AccountBook::Posting credit = getPosting("bob", 9);
    bookEntry.postings = {debit, credit};
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::INVALID_REQUEST);

    // unknown customer account, unknown kind, unknown currency, wrong currency
    credit.amount = 10;
    credit.accountName = "carol";
    bookEntry.postings = {debit, credit};
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    credit.accountName = "bob";
    bookEntry.postings = {debit, credit};
    bookEntry.currencyCode = "USD";
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH);
    bookEntry.currencyCode = "XYZ";
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::INVALID_REQUEST);
    bookEntry.currencyCode = "EUR";
    bookEntry.entryKindType = LedgerDefinitions::EntryKindType::UNKNOWN;
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::INVALID_REQUEST);

    // a hold with postings, a transfer without, a posting to a name that is no account
    bookEntry.entryKindType = LedgerDefinitions::EntryKindType::HOLD;
    bookEntry.holdKey = holdKey;
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::INVALID_REQUEST);
    bookEntry.entryKindType = LedgerDefinitions::EntryKindType::TRANSFER;
    bookEntry.postings.clear();
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::INVALID_REQUEST);
    credit.accountName = "@bogus";
    bookEntry.postings = {debit, credit};
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(getSnapshot(book) == before);

    // overflow of a balance leaves everything as it was
    AccountBook::AccountBook largeBook;
    const AccountBook::AccountState bob = getAccount("bob",
                                                     "EUR",
                                                     std::numeric_limits<int64_t>::max());
    REQUIRE(largeBook.addAccount(bob));
    const std::string largeBefore = getSnapshot(largeBook);
    credit.accountName = "bob";
    credit.amount = 1;
    debit.accountName = "@external:EUR";
    debit.amount = -1;
    bookEntry.postings = {debit, credit};
    REQUIRE(largeBook.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::AMOUNT_OVERFLOW);
    REQUIRE(getSnapshot(largeBook) == largeBefore);
}

TEST_CASE_METHOD(TestAccountBook,
                 "Applying an entry checks the account and the hold that it names",
                 "[AccountBook][testApplyEntryHold]")
{
    // an opening of a known account is refused
    const std::string before = getSnapshot(book);
    AccountBook::BookEntry bookEntry;
    bookEntry.entryKindType = LedgerDefinitions::EntryKindType::OPEN;
    bookEntry.accountName = "alice";
    bookEntry.currencyCode = "EUR";
    bookEntry.amount = 5;
    bookEntry.postings = {getPosting("@external:EUR", -5), getPosting("alice", 5)};
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::ACCOUNT_EXISTS);

    // a hold needs a key, an amount above zero and a key that is not open
    bookEntry.entryKindType = LedgerDefinitions::EntryKindType::HOLD;
    bookEntry.postings.clear();
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::INVALID_REQUEST);
    bookEntry.holdKey = holdKey;
    bookEntry.amount = 0;
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::INVALID_REQUEST);
    bookEntry.amount = 5;
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    const std::string held = getSnapshot(book);
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST);

    // a settlement and a release must end an open hold of their account and amount
    bookEntry.entryKindType = LedgerDefinitions::EntryKindType::RELEASE;
    bookEntry.holdKey = otherHoldKey;
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND);
    bookEntry.holdKey = holdKey;
    bookEntry.amount = 4;
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND);
    bookEntry.amount = 5;
    bookEntry.accountName = "bob";
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND);
    bookEntry.entryKindType = LedgerDefinitions::EntryKindType::SETTLE;
    bookEntry.postings = {getPosting("bob", -5), getPosting("@clearing:EUR", 5)};
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND);
    REQUIRE(getSnapshot(book) == held);

    // the right release ends the hold, so the book is as before
    bookEntry.entryKindType = LedgerDefinitions::EntryKindType::RELEASE;
    bookEntry.accountName = "alice";
    bookEntry.postings.clear();
    REQUIRE(book.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getSnapshot(book) == before);
}

TEST_CASE_METHOD(TestAccountBook,
                 "Applying an entry that posts to one account twice checks the running balance",
                 "[AccountBook][testApplyEntryRunningBalance]")
{
    // bob is one cent below the limit, two postings of one cent each would pass one by one
    AccountBook::AccountBook largeBook;
    REQUIRE(largeBook.addAccount(getAccount("bob", "EUR", std::numeric_limits<int64_t>::max() - 1)));
    const std::string before = getSnapshot(largeBook);
    AccountBook::BookEntry bookEntry;
    bookEntry.entryKindType = LedgerDefinitions::EntryKindType::DEPOSIT;
    bookEntry.accountName = "bob";
    bookEntry.currencyCode = "EUR";
    bookEntry.amount = 2;
    bookEntry.postings = {getPosting("@external:EUR", -2),
                          getPosting("bob", 1),
                          getPosting("bob", 1)};
    REQUIRE(largeBook.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::AMOUNT_OVERFLOW);
    REQUIRE(getSnapshot(largeBook) == before);

    // a running balance that stays in range reaches the limit
    bookEntry.amount = 1;
    bookEntry.postings = {getPosting("bob", -1),
                          getPosting("bob", 2),
                          getPosting("@external:EUR", -1)};
    REQUIRE(largeBook.applyEntry(bookEntry) == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getBalance(largeBook, "bob") == std::numeric_limits<int64_t>::max());
}

TEST_CASE_METHOD(TestAccountBook,
                 "A book is conserved only when every currency sums to zero",
                 "[AccountBook][testConserved]")
{
    // a book of customers alone does not sum to zero
    AccountBook::AccountBook loose;
    AccountBook::AccountState carol = getAccount("carol", "EUR", 100);
    REQUIRE(loose.addAccount(carol));
    REQUIRE_FALSE(loose.getConserved());
    REQUIRE(loose.getCurrencyTotals().at("EUR") == 100);

    // balancing system account makes it conserved
    AccountBook::AccountState external = getAccount("@external:EUR", "EUR", -100);
    REQUIRE(loose.addAccount(external));
    REQUIRE(loose.getConserved());

    // a negative customer balance never enters a book
    AccountBook::AccountBook negative;
    carol.balance = -100;
    REQUIRE_FALSE(negative.addAccount(carol));

    // two currencies are summed apart
    AccountBook::AccountBook mixed;
    carol.balance = 100;
    const AccountBook::AccountState dollars = getAccount("@external:USD", "USD", -100);
    REQUIRE(mixed.addAccount(carol));
    REQUIRE(mixed.addAccount(external));
    REQUIRE(mixed.addAccount(dollars));
    REQUIRE_FALSE(mixed.getConserved());
    REQUIRE(mixed.getCurrencyTotals().at("USD") == -100);
    REQUIRE(mixed.getCurrencyTotals().at("EUR") == 0);
}

TEST_CASE_METHOD(TestAccountBook,
                 "A currency total that leaves the range stays at its limit",
                 "[AccountBook][testCurrencyTotals]")
{
    // the system accounts come first and leave the range below, the customers would bring it back to zero
    AccountBook::AccountBook largeBook;
    const int64_t maximum = std::numeric_limits<int64_t>::max();
    REQUIRE(largeBook.addAccount(getAccount("@clearing:EUR", "EUR", -maximum)));
    REQUIRE(largeBook.addAccount(getAccount("@external:EUR", "EUR", -maximum)));
    REQUIRE(largeBook.addAccount(getAccount("alice", "EUR", maximum)));
    REQUIRE(largeBook.addAccount(getAccount("bob", "EUR", 1)));

    // the real sum is far below zero, so the total stays at the limit and the book is not conserved
    REQUIRE(largeBook.getCurrencyTotals().at("EUR") == std::numeric_limits<int64_t>::min());
    REQUIRE_FALSE(largeBook.getConserved());
}

TEST_CASE_METHOD(TestAccountBook,
                 "A long random run keeps every currency conserved and no customer below zero",
                 "[AccountBook][testRandomRun]")
{
    // names and a fixed seed make the run repeatable
    std::mt19937 generator(20261208);
    const std::vector<std::string> names = {"a1", "b2", "c3", "d4", "e5"};
    AccountBook::AccountBook randomBook;
    AccountBook::BookEntry bookEntry;
    for (size_t index = 0; index < names.size(); ++index) {
        REQUIRE(
            randomBook.openAccount(names.at(index), "owner", Money::Money(1000, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    }
    std::vector<std::vector<uint8_t>> openHolds;
    size_t acceptedCount = 0;
    for (size_t step = 0; step < 2000; ++step) {
        const size_t first = generator() % names.size();
        const size_t second = generator() % names.size();
        const int64_t amount = static_cast<int64_t>(generator() % 1500) + 1;
        const size_t choice = generator() % 6;
        LedgerDefinitions::LedgerStatusType status = LedgerDefinitions::LedgerStatusType::UNKNOWN;
        if (choice == 0) {
            status = randomBook.deposit(names.at(first), Money::Money(amount, "EUR"), bookEntry);
        } else if (choice == 1) {
            status = randomBook.withdraw(names.at(first), Money::Money(amount, "EUR"), bookEntry);
        } else if (choice == 2) {
            status = randomBook.transfer(names.at(first),
                                         names.at(second),
                                         Money::Money(amount, "EUR"),
                                         bookEntry);
        } else if (choice == 3) {
            const std::vector<uint8_t> key(LedgerDefinitions::HOLD_KEY_SIZE,
                                           static_cast<uint8_t>(step % 250 + 1));
            status = randomBook.hold(key, names.at(first), Money::Money(amount, "EUR"), bookEntry);
            if (status == LedgerDefinitions::LedgerStatusType::ACCEPTED) {
                openHolds.push_back(key);
            }
        } else if (!openHolds.empty()) {
            const std::vector<uint8_t> key = openHolds.back();
            openHolds.pop_back();
            status = choice == 4 ? randomBook.settle(key, bookEntry)
                                 : randomBook.release(key, bookEntry);
        }

        // an accepted entry sums to zero and the book stays conserved, a refused one leaves nothing behind
        if (status == LedgerDefinitions::LedgerStatusType::ACCEPTED) {
            ++acceptedCount;
            REQUIRE(getPostingSum(bookEntry) == 0);
        }
        REQUIRE(randomBook.getConserved());
    }
    REQUIRE(acceptedCount > static_cast<size_t>(500));
}
