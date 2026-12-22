#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/ledger/include/LedgerDefinitions.h"
#include "../apps/ledger/include/Money.h"

using namespace netcom;

class TestMoney
{
public:
    /*
     * Money test fixture.
     */
    TestMoney()
        : untouched(42, "GBP")
    {
        // nothing to prepare, every test builds its own money
    }
    ~TestMoney() = default;

    /*
     * Get the eleven bytes of an amount in minor units followed by three letters.
     */
    [[nodiscard]] static std::vector<uint8_t> getMoneyBytes(const uint64_t pattern,
                                                            const std::vector<uint8_t> &letters)
    {
        // amount big-endian, then the letters as they are
        static constexpr size_t byteShift = 8;
        std::vector<uint8_t> bytes;
        for (size_t index = 0; index < sizeof(uint64_t); ++index) {
            const size_t shift = (sizeof(uint64_t) - 1 - index) * byteShift;
            bytes.push_back(static_cast<uint8_t>((pattern >> shift) & 0xFF));
        }
        bytes.insert(bytes.end(), letters.cbegin(), letters.cend());

        // expose the bytes
        return bytes;
    }

    // delete copy and move operators
    TestMoney(const TestMoney &other) = delete;
    TestMoney &operator=(const TestMoney &other) = delete;
    TestMoney(TestMoney &&other) noexcept = delete;
    TestMoney &operator=(TestMoney &&other) noexcept = delete;

protected:
    const Money::Money untouched; // money that a refused operation must leave in its result
};

TEST_CASE_METHOD(TestMoney,
                 "Money status type can be converted to string",
                 "[Money][fromMoneyStatusType]")
{
    // check every value by its name
    REQUIRE(Money::fromMoneyStatusType(Money::MoneyStatusType::UNKNOWN) == "UNKNOWN");
    REQUIRE(Money::fromMoneyStatusType(Money::MoneyStatusType::VALID) == "VALID");
    REQUIRE(Money::fromMoneyStatusType(Money::MoneyStatusType::CURRENCY_MISMATCH)
            == "CURRENCY_MISMATCH");
    REQUIRE(Money::fromMoneyStatusType(Money::MoneyStatusType::OUT_OF_RANGE) == "OUT_OF_RANGE");
    REQUIRE(Money::fromMoneyStatusType(Money::MoneyStatusType::UNKNOWN_CURRENCY)
            == "UNKNOWN_CURRENCY");
    REQUIRE(Money::fromMoneyStatusType(Money::MoneyStatusType::MALFORMED) == "MALFORMED");

    // check a value outside the enum
    REQUIRE(Money::fromMoneyStatusType(static_cast<Money::MoneyStatusType>(0xFF)) == "UNKNOWN");
}

TEST_CASE_METHOD(TestMoney,
                 "Money status type can be converted from string",
                 "[Money][toMoneyStatusType]")
{
    // check every name
    REQUIRE(Money::toMoneyStatusType("UNKNOWN") == Money::MoneyStatusType::UNKNOWN);
    REQUIRE(Money::toMoneyStatusType("VALID") == Money::MoneyStatusType::VALID);
    REQUIRE(Money::toMoneyStatusType("CURRENCY_MISMATCH")
            == Money::MoneyStatusType::CURRENCY_MISMATCH);
    REQUIRE(Money::toMoneyStatusType("OUT_OF_RANGE") == Money::MoneyStatusType::OUT_OF_RANGE);
    REQUIRE(Money::toMoneyStatusType("UNKNOWN_CURRENCY")
            == Money::MoneyStatusType::UNKNOWN_CURRENCY);
    REQUIRE(Money::toMoneyStatusType("MALFORMED") == Money::MoneyStatusType::MALFORMED);

    // check texts that name no value
    REQUIRE(Money::toMoneyStatusType("") == Money::MoneyStatusType::UNKNOWN);
    REQUIRE(Money::toMoneyStatusType("valid") == Money::MoneyStatusType::UNKNOWN);
    REQUIRE(Money::toMoneyStatusType("VALID ") == Money::MoneyStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestMoney,
                 "Currency table gives the decimal places of every code",
                 "[Money][getMinorUnitCount]")
{
    // check every code of the table
    size_t minorUnitCount = 99;
    REQUIRE(Money::getMinorUnitCount("EUR", minorUnitCount));
    REQUIRE(minorUnitCount == static_cast<size_t>(2));
    REQUIRE(Money::getMinorUnitCount("USD", minorUnitCount));
    REQUIRE(minorUnitCount == static_cast<size_t>(2));
    REQUIRE(Money::getMinorUnitCount("GBP", minorUnitCount));
    REQUIRE(minorUnitCount == static_cast<size_t>(2));
    REQUIRE(Money::getMinorUnitCount("CHF", minorUnitCount));
    REQUIRE(minorUnitCount == static_cast<size_t>(2));
    REQUIRE(Money::getMinorUnitCount("TRY", minorUnitCount));
    REQUIRE(minorUnitCount == static_cast<size_t>(2));
    REQUIRE(Money::getMinorUnitCount("JPY", minorUnitCount));
    REQUIRE(minorUnitCount == static_cast<size_t>(0));
    REQUIRE(Money::getMinorUnitCount("KWD", minorUnitCount));
    REQUIRE(minorUnitCount == static_cast<size_t>(3));

    // check codes outside the table, they leave the count alone
    minorUnitCount = 99;
    const std::vector<std::string> unknownCodes
        = {"", "XXX", "eur", "EU", "EURO", "BTC", " EUR", "EUR "};
    std::for_each(unknownCodes.cbegin(),
                  unknownCodes.cend(),
                  [&minorUnitCount](const std::string &unknownCode) {
                      REQUIRE_FALSE(Money::getMinorUnitCount(unknownCode, minorUnitCount));
                      REQUIRE(minorUnitCount == static_cast<size_t>(99));
                  });
}

TEST_CASE_METHOD(TestMoney,
                 "Money keeps its amount and its code and is valid only with a code of the table",
                 "[Money][getValid]")
{
    // check the default money, zero of no currency
    const Money::Money defaultMoney;
    REQUIRE(defaultMoney.getAmount() == static_cast<int64_t>(0));
    REQUIRE(defaultMoney.getCurrencyCode().empty());
    REQUIRE_FALSE(defaultMoney.getValid());
    REQUIRE(defaultMoney.getBytes().empty());

    // check money of the table and money outside it
    const Money::Money euros(-2500, "EUR");
    REQUIRE(euros.getAmount() == static_cast<int64_t>(-2500));
    REQUIRE(euros.getCurrencyCode() == "EUR");
    REQUIRE(euros.getValid());
    REQUIRE_FALSE(Money::Money(1, "XYZ").getValid());
    REQUIRE_FALSE(Money::Money(1, "eur").getValid());

    // check that equality needs the same amount and the same currency
    REQUIRE(euros.getEqual(Money::Money(-2500, "EUR")));
    REQUIRE_FALSE(euros.getEqual(Money::Money(-2501, "EUR")));
    REQUIRE_FALSE(euros.getEqual(Money::Money(-2500, "USD")));

    // check that a copy is equal and independent
    Money::Money copy(euros);
    REQUIRE(copy.getEqual(euros));
    copy = Money::Money(7, "JPY");
    REQUIRE(euros.getAmount() == static_cast<int64_t>(-2500));
    REQUIRE(copy.getCurrencyCode() == "JPY");
}

TEST_CASE_METHOD(TestMoney, "Money adds amounts of the same currency", "[Money][add]")
{
    // check a sum
    Money::Money result(1, "USD");
    REQUIRE(Money::Money(2500, "EUR").add(Money::Money(-300, "EUR"), result)
            == Money::MoneyStatusType::VALID);
    REQUIRE(result.getAmount() == static_cast<int64_t>(2200));
    REQUIRE(result.getCurrencyCode() == "EUR");

    // check a result that is also an operand
    Money::Money balance(100, "KWD");
    REQUIRE(balance.add(balance, balance) == Money::MoneyStatusType::VALID);
    REQUIRE(balance.getAmount() == static_cast<int64_t>(200));

    // check that both ends of the range are reached exactly
    const int64_t largest = std::numeric_limits<int64_t>::max();
    const int64_t smallest = std::numeric_limits<int64_t>::min();
    REQUIRE(Money::Money(largest - 1, "EUR").add(Money::Money(1, "EUR"), result)
            == Money::MoneyStatusType::VALID);
    REQUIRE(result.getAmount() == largest);
    REQUIRE(Money::Money(smallest + 1, "EUR").add(Money::Money(-1, "EUR"), result)
            == Money::MoneyStatusType::VALID);
    REQUIRE(result.getAmount() == smallest);

    // check sums above and below the range, the result keeps its value
    result = untouched;
    REQUIRE(Money::Money(largest, "EUR").add(Money::Money(1, "EUR"), result)
            == Money::MoneyStatusType::OUT_OF_RANGE);
    REQUIRE(result.getEqual(untouched));
    REQUIRE(Money::Money(1, "EUR").add(Money::Money(largest, "EUR"), result)
            == Money::MoneyStatusType::OUT_OF_RANGE);
    REQUIRE(result.getEqual(untouched));
    REQUIRE(Money::Money(smallest, "EUR").add(Money::Money(-1, "EUR"), result)
            == Money::MoneyStatusType::OUT_OF_RANGE);
    REQUIRE(result.getEqual(untouched));
    REQUIRE(Money::Money(smallest, "EUR").add(Money::Money(smallest, "EUR"), result)
            == Money::MoneyStatusType::OUT_OF_RANGE);
    REQUIRE(result.getEqual(untouched));

    // check that an operand which is also the result keeps its value after a refusal
    Money::Money highest(largest, "EUR");
    REQUIRE(highest.add(Money::Money(1, "EUR"), highest) == Money::MoneyStatusType::OUT_OF_RANGE);
    REQUIRE(highest.getAmount() == largest);

    // check that different currencies are never combined
    REQUIRE(Money::Money(1, "EUR").add(Money::Money(1, "USD"), result)
            == Money::MoneyStatusType::CURRENCY_MISMATCH);
    REQUIRE(result.getEqual(untouched));
    REQUIRE(Money::Money(1, "EUR").add(Money::Money(1, "eur"), result)
            == Money::MoneyStatusType::CURRENCY_MISMATCH);
    REQUIRE(result.getEqual(untouched));
    REQUIRE(Money::Money(1, "XYZ").add(Money::Money(1, "XYZ"), result)
            == Money::MoneyStatusType::UNKNOWN_CURRENCY);
    REQUIRE(result.getEqual(untouched));
}

TEST_CASE_METHOD(TestMoney, "Money subtracts amounts of the same currency", "[Money][subtract]")
{
    // check a difference
    Money::Money result(1, "USD");
    REQUIRE(Money::Money(2500, "EUR").subtract(Money::Money(3000, "EUR"), result)
            == Money::MoneyStatusType::VALID);
    REQUIRE(result.getAmount() == static_cast<int64_t>(-500));
    REQUIRE(result.getCurrencyCode() == "EUR");

    // check a result that is also an operand
    Money::Money balance(200, "KWD");
    REQUIRE(balance.subtract(Money::Money(50, "KWD"), balance) == Money::MoneyStatusType::VALID);
    REQUIRE(balance.getAmount() == static_cast<int64_t>(150));

    // check that both ends of the range are reached exactly
    const int64_t largest = std::numeric_limits<int64_t>::max();
    const int64_t smallest = std::numeric_limits<int64_t>::min();
    REQUIRE(Money::Money(largest, "EUR").subtract(Money::Money(largest, "EUR"), result)
            == Money::MoneyStatusType::VALID);
    REQUIRE(result.getAmount() == static_cast<int64_t>(0));
    REQUIRE(Money::Money(-1, "EUR").subtract(Money::Money(largest, "EUR"), result)
            == Money::MoneyStatusType::VALID);
    REQUIRE(result.getAmount() == smallest);
    REQUIRE(Money::Money(0, "EUR").subtract(Money::Money(smallest + 1, "EUR"), result)
            == Money::MoneyStatusType::VALID);
    REQUIRE(result.getAmount() == largest);

    // check differences above and below the range, the result keeps its value
    result = untouched;
    REQUIRE(Money::Money(largest, "EUR").subtract(Money::Money(-1, "EUR"), result)
            == Money::MoneyStatusType::OUT_OF_RANGE);
    REQUIRE(result.getEqual(untouched));
    REQUIRE(Money::Money(smallest, "EUR").subtract(Money::Money(1, "EUR"), result)
            == Money::MoneyStatusType::OUT_OF_RANGE);
    REQUIRE(result.getEqual(untouched));
    REQUIRE(Money::Money(0, "EUR").subtract(Money::Money(smallest, "EUR"), result)
            == Money::MoneyStatusType::OUT_OF_RANGE);
    REQUIRE(result.getEqual(untouched));

    // check that different currencies are never combined
    REQUIRE(Money::Money(1, "EUR").subtract(Money::Money(1, "USD"), result)
            == Money::MoneyStatusType::CURRENCY_MISMATCH);
    REQUIRE(result.getEqual(untouched));
    REQUIRE(Money::Money(1, "XYZ").subtract(Money::Money(1, "XYZ"), result)
            == Money::MoneyStatusType::UNKNOWN_CURRENCY);
    REQUIRE(result.getEqual(untouched));
}

TEST_CASE_METHOD(TestMoney, "Money negates its amount", "[Money][negate]")
{
    // check a result that is also the operand, twice
    Money::Money balance(150, "KWD");
    REQUIRE(balance.negate(balance) == Money::MoneyStatusType::VALID);
    REQUIRE(balance.getAmount() == static_cast<int64_t>(-150));
    REQUIRE(balance.negate(balance) == Money::MoneyStatusType::VALID);
    REQUIRE(balance.getAmount() == static_cast<int64_t>(150));

    // check the smallest value, it has no opposite
    const int64_t largest = std::numeric_limits<int64_t>::max();
    const int64_t smallest = std::numeric_limits<int64_t>::min();
    Money::Money result(untouched);
    REQUIRE(Money::Money(smallest, "EUR").negate(result) == Money::MoneyStatusType::OUT_OF_RANGE);
    REQUIRE(result.getEqual(untouched));
    REQUIRE(Money::Money(smallest + 1, "EUR").negate(result) == Money::MoneyStatusType::VALID);
    REQUIRE(result.getAmount() == largest);

    // check that the smallest value keeps itself after a refusal
    Money::Money lowest(smallest, "EUR");
    REQUIRE(lowest.negate(lowest) == Money::MoneyStatusType::OUT_OF_RANGE);
    REQUIRE(lowest.getAmount() == smallest);

    // check money outside the table
    result = untouched;
    REQUIRE(Money::Money().negate(result) == Money::MoneyStatusType::UNKNOWN_CURRENCY);
    REQUIRE(result.getEqual(untouched));
}

TEST_CASE_METHOD(TestMoney, "Money prints the decimal places of its currency", "[Money][getText]")
{
    // check two, no and three decimal places
    REQUIRE(Money::Money(-2500, "EUR").getText() == "-25.00 EUR");
    REQUIRE(Money::Money(1500, "JPY").getText() == "1500 JPY");
    REQUIRE(Money::Money(1250, "KWD").getText() == "1.250 KWD");

    // check zero, small and padded fractions
    REQUIRE(Money::Money(0, "EUR").getText() == "0.00 EUR");
    REQUIRE(Money::Money(5, "USD").getText() == "0.05 USD");
    REQUIRE(Money::Money(-1, "GBP").getText() == "-0.01 GBP");
    REQUIRE(Money::Money(100, "CHF").getText() == "1.00 CHF");
    REQUIRE(Money::Money(7, "KWD").getText() == "0.007 KWD");
    REQUIRE(Money::Money(-1, "JPY").getText() == "-1 JPY");
    REQUIRE(Money::Money(123456789, "TRY").getText() == "1234567.89 TRY");

    // check both ends of the 64-bit range
    REQUIRE(Money::Money(std::numeric_limits<int64_t>::max(), "EUR").getText()
            == "92233720368547758.07 EUR");
    REQUIRE(Money::Money(std::numeric_limits<int64_t>::min(), "EUR").getText()
            == "-92233720368547758.08 EUR");
    REQUIRE(Money::Money(std::numeric_limits<int64_t>::min(), "JPY").getText()
            == "-9223372036854775808 JPY");
    REQUIRE(Money::Money(std::numeric_limits<int64_t>::min(), "KWD").getText()
            == "-9223372036854775.808 KWD");

    // check money outside the table, a whole number with its code, and the default money
    REQUIRE(Money::Money(12, "XYZ").getText() == "12 XYZ");
    REQUIRE(Money::Money().getText() == "0");
}

TEST_CASE_METHOD(TestMoney, "Money has the 11 bytes of the extension 1", "[Money][getBytes]")
{
    // check the amount big-endian followed by the three letters
    const std::vector<uint8_t> euroBytes
        = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xF6, 0x3C, 'E', 'U', 'R'};
    REQUIRE(Money::Money(-2500, "EUR").getBytes() == euroBytes);
    const std::vector<uint8_t> yenBytes = {0, 0, 0, 0, 0, 0, 0x05, 0xDC, 'J', 'P', 'Y'};
    REQUIRE(Money::Money(1500, "JPY").getBytes() == yenBytes);
    const std::vector<uint8_t> highestBytes
        = {0x7F, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 'K', 'W', 'D'};
    REQUIRE(Money::Money(std::numeric_limits<int64_t>::max(), "KWD").getBytes() == highestBytes);
    const std::vector<uint8_t> lowestBytes = {0x80, 0, 0, 0, 0, 0, 0, 0, 'U', 'S', 'D'};
    REQUIRE(Money::Money(std::numeric_limits<int64_t>::min(), "USD").getBytes() == lowestBytes);

    // check money outside the table, it has no bytes
    REQUIRE(Money::Money(1, "XYZ").getBytes().empty());
    REQUIRE(Money::Money(1, "EU").getBytes().empty());
}

TEST_CASE_METHOD(TestMoney,
                 "Money survives the round trip through its bytes",
                 "[Money][testRoundTrip]")
{
    // values around zero and both ends of the range in every currency of the table
    const std::vector<std::string> currencyCodes = {"EUR", "USD", "GBP", "CHF", "TRY", "JPY", "KWD"};
    const std::vector<int64_t> amounts = {0,
                                          1,
                                          -1,
                                          255,
                                          256,
                                          -256,
                                          2500,
                                          -2500,
                                          4294967296LL,
                                          -4294967297LL,
                                          std::numeric_limits<int64_t>::max(),
                                          std::numeric_limits<int64_t>::min(),
                                          std::numeric_limits<int64_t>::min() + 1};

    // check that every amount of every currency reads back equal
    std::for_each(currencyCodes.cbegin(),
                  currencyCodes.cend(),
                  [&amounts](const std::string &currencyCode) {
                      std::for_each(amounts.cbegin(),
                                    amounts.cend(),
                                    [&currencyCode](const int64_t amount) {
                                        const Money::Money money(amount, currencyCode);
                                        const std::vector<uint8_t> bytes = money.getBytes();
                                        REQUIRE(bytes.size() == LedgerDefinitions::MONEY_SIZE);
                                        Money::Money readMoney;
                                        REQUIRE(
                                            Money::readMoney(bytes.data(), bytes.size(), readMoney)
                                            == Money::MoneyStatusType::VALID);
                                        REQUIRE(readMoney.getEqual(money));
                                    });
                  });
}

TEST_CASE_METHOD(TestMoney,
                 "Reading money refuses every size, letter and currency that is wrong",
                 "[Money][readMoney]")
{
    // check the valid bytes of both ends of the range
    const std::vector<uint8_t> euroBytes = getMoneyBytes(static_cast<uint64_t>(-2500LL),
                                                         {'E', 'U', 'R'});
    Money::Money money;
    REQUIRE(Money::readMoney(euroBytes.data(), euroBytes.size(), money)
            == Money::MoneyStatusType::VALID);
    REQUIRE(money.getEqual(Money::Money(-2500, "EUR")));
    const std::vector<uint8_t> lowestBytes = getMoneyBytes(0x8000000000000000ULL, {'U', 'S', 'D'});
    REQUIRE(Money::readMoney(lowestBytes.data(), lowestBytes.size(), money)
            == Money::MoneyStatusType::VALID);
    REQUIRE(money.getAmount() == std::numeric_limits<int64_t>::min());
    REQUIRE(money.getCurrencyCode() == "USD");

    // check every size but 11, the eleven letters X are an unknown code, the money keeps its value
    money = untouched;
    for (size_t size = 0; size <= LedgerDefinitions::MONEY_SIZE + 5; ++size) {
        const std::vector<uint8_t> bytes(size, 'X');
        const uint8_t *data = bytes.empty() ? nullptr : bytes.data();
        const Money::MoneyStatusType expectedStatusType
            = size == LedgerDefinitions::MONEY_SIZE ? Money::MoneyStatusType::UNKNOWN_CURRENCY
                                                    : Money::MoneyStatusType::MALFORMED;
        REQUIRE(Money::readMoney(data, bytes.size(), money) == expectedStatusType);
        REQUIRE(money.getEqual(untouched));
    }
    REQUIRE(Money::readMoney(nullptr, LedgerDefinitions::MONEY_SIZE, money)
            == Money::MoneyStatusType::MALFORMED);
    REQUIRE(money.getEqual(untouched));

    // check letters that are no uppercase ASCII
    const std::vector<std::vector<uint8_t>> wrongLetters = {{'e', 'u', 'r'},
                                                            {'E', 'u', 'R'},
                                                            {'E', 'U', '1'},
                                                            {'E', 'U', ' '},
                                                            {'E', 'U', 0},
                                                            {'E', 'U', 0xC9},
                                                            {'@', 'U', 'R'},
                                                            {'E', 'U', '['}};
    std::for_each(wrongLetters.cbegin(),
                  wrongLetters.cend(),
                  [this, &money](const std::vector<uint8_t> &letters) {
                      const std::vector<uint8_t> bytes = getMoneyBytes(100, letters);
                      REQUIRE(Money::readMoney(bytes.data(), bytes.size(), money)
                              == Money::MoneyStatusType::MALFORMED);
                      REQUIRE(money.getEqual(untouched));
                  });

    // check letters of codes outside the table
    const std::vector<std::vector<uint8_t>> unknownCodes = {{'X', 'Y', 'Z'},
                                                            {'A', 'A', 'A'},
                                                            {'B', 'T', 'C'},
                                                            {'E', 'U', 'S'},
                                                            {'Z', 'Z', 'Z'}};
    std::for_each(unknownCodes.cbegin(),
                  unknownCodes.cend(),
                  [this, &money](const std::vector<uint8_t> &letters) {
                      const std::vector<uint8_t> bytes = getMoneyBytes(100, letters);
                      REQUIRE(Money::readMoney(bytes.data(), bytes.size(), money)
                              == Money::MoneyStatusType::UNKNOWN_CURRENCY);
                      REQUIRE(money.getEqual(untouched));
                  });

    // check that valid bytes still read after all the refusals
    const std::vector<uint8_t> validBytes = getMoneyBytes(100, {'E', 'U', 'R'});
    REQUIRE(Money::readMoney(validBytes.data(), validBytes.size(), money)
            == Money::MoneyStatusType::VALID);
    REQUIRE(money.getEqual(Money::Money(100, "EUR")));
}

TEST_CASE_METHOD(TestMoney,
                 "Sums of 0.10 stay exact in minor units where a double drifts (L059 drift chart)",
                 "[Money][testDrift]")
{
    // one transfer of 0.10 EUR is 10 minor units, the int64 column of the drift chart
    const std::vector<int64_t> transferCounts = {10, 100, 1000, 10000, 100000, 1000000, 10000000};
    const Money::Money tenth(10, "EUR");
    std::for_each(transferCounts.cbegin(),
                  transferCounts.cend(),
                  [&tenth](const int64_t transferCount) {
                      // add the tenth as often as the count says
                      Money::Money total(0, "EUR");
                      bool sumsValid = true;
                      for (int64_t transfer = 0; transfer < transferCount; ++transfer) {
                          sumsValid = total.add(tenth, total) == Money::MoneyStatusType::VALID
                                      && sumsValid;
                      }
                      REQUIRE(sumsValid);

                      // the sum is exact, ten minor units for every transfer
                      const int64_t error = total.getAmount() - transferCount * 10;
                      REQUIRE(error == static_cast<int64_t>(0));
                      WARN("drift int64 transfers=" + std::to_string(transferCount) + " sum="
                           + total.getText() + " minor_units=" + std::to_string(total.getAmount())
                           + " error=" + std::to_string(error));
                  });
}
