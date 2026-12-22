#ifndef NETCOM_MONEY_H
#define NETCOM_MONEY_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace netcom::Money {

/*
 * Money status type.
 */
enum class MoneyStatusType : uint8_t {
    UNKNOWN = 0,           // unknown money status
    VALID = 1,             // amount and currency are valid
    CURRENCY_MISMATCH = 2, // two amounts of different currencies were combined
    OUT_OF_RANGE = 3,      // result would leave the 64-bit range
    UNKNOWN_CURRENCY = 4,  // currency code is not in the currency table
    MALFORMED = 5,         // bytes are not a money extension
};

/*
 * Money status type to string.
 */
std::string_view fromMoneyStatusType(MoneyStatusType moneyStatusType);

/*
 * String to money status type.
 */
MoneyStatusType toMoneyStatusType(std::string_view moneyStatusType);

/*
 * Get the number of decimal places of a currency of the currency table, false for an unknown code.
 * The table holds EUR, USD, GBP, CHF and TRY with 2, JPY with 0 and KWD with 3 decimal places.
 */
[[nodiscard]] bool getMinorUnitCount(std::string_view currencyCode, size_t &minorUnitCount);

class Money final
{
public:
    /*
     * Amount of money as a signed 64-bit count of minor units (cents) with its ISO 4217 currency code.
     * Money never touches a floating point number; arithmetic is checked and reports an overflow.
     * The default money is zero of no currency and is not valid.
     */
    Money();
    explicit Money(int64_t amount, std::string_view currencyCode);
    ~Money() = default;

    // default copy constructor and copy assignment operator
    Money(const Money &) = default;
    Money &operator=(const Money &) = default;

    // default move constructor and move assignment operator
    Money(Money &&) = default;
    Money &operator=(Money &&) = default;

public:
    /*
     * Get the sum of this and another amount of the same currency.
     */
    [[nodiscard]] MoneyStatusType add(const Money &money, Money &sum) const;

    /*
     * Get the difference of this and another amount of the same currency.
     */
    [[nodiscard]] MoneyStatusType subtract(const Money &money, Money &difference) const;

    /*
     * Get the amount with the opposite sign, the smallest 64-bit value is OUT_OF_RANGE.
     */
    [[nodiscard]] MoneyStatusType negate(Money &negated) const;

public:
    /*
     * Get the amount in minor units.
     */
    [[nodiscard]] int64_t getAmount() const;

    /*
     * Get the ISO 4217 currency code.
     */
    [[nodiscard]] std::string getCurrencyCode() const;

    /*
     * Get whether the currency code is in the currency table.
     */
    [[nodiscard]] bool getValid() const;

    /*
     * Get whether another amount has the same value and currency.
     */
    [[nodiscard]] bool getEqual(const Money &money) const;

    /*
     * Get the amount as text with the decimal places of its currency, such as "-25.00 EUR" or "1500 JPY".
     */
    [[nodiscard]] std::string getText() const;

    /*
     * Get the 11 bytes of the money extension: the amount big-endian, then the three letters of the code.
     */
    [[nodiscard]] std::vector<uint8_t> getBytes() const;

private:
    int64_t amount;           // amount in minor units
    std::string currencyCode; // ISO 4217 currency code, empty for none
};

/*
 * Read money from the bytes of a money extension, MALFORMED for a wrong size and UNKNOWN_CURRENCY for an unknown code.
 */
[[nodiscard]] MoneyStatusType readMoney(const uint8_t *data, size_t size, Money &money);

} // namespace netcom::Money

#endif // NETCOM_MONEY_H
