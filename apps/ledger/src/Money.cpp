#include "../include/Money.h"

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

#include "../include/LedgerDefinitions.h"

namespace netcom::Money {

namespace {

/*
 * Get whether a character is an uppercase ASCII letter.
 */
bool getUppercaseLetter(const uint8_t character)
{
    // letters of the ISO 4217 codes
    return character >= static_cast<uint8_t>('A') && character <= static_cast<uint8_t>('Z');
}

/*
 * Get the power of ten of a number of decimal places.
 */
uint64_t getPowerOfTen(const size_t exponent)
{
    // multiply in unsigned numbers, the table has at most three places
    uint64_t power = 1;
    for (size_t index = 0; index < exponent; ++index) {
        power *= 10;
    }
    return power;
}

} // namespace

std::string_view fromMoneyStatusType(const MoneyStatusType moneyStatusType)
{
    switch (moneyStatusType) {
    case MoneyStatusType::VALID: {
        return {"VALID"};
    }
    case MoneyStatusType::CURRENCY_MISMATCH: {
        return {"CURRENCY_MISMATCH"};
    }
    case MoneyStatusType::OUT_OF_RANGE: {
        return {"OUT_OF_RANGE"};
    }
    case MoneyStatusType::UNKNOWN_CURRENCY: {
        return {"UNKNOWN_CURRENCY"};
    }
    case MoneyStatusType::MALFORMED: {
        return {"MALFORMED"};
    }
    case MoneyStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

MoneyStatusType toMoneyStatusType(const std::string_view moneyStatusType)
{
    if (moneyStatusType == std::string_view("VALID")) {
        return MoneyStatusType::VALID;
    }
    if (moneyStatusType == std::string_view("CURRENCY_MISMATCH")) {
        return MoneyStatusType::CURRENCY_MISMATCH;
    }
    if (moneyStatusType == std::string_view("OUT_OF_RANGE")) {
        return MoneyStatusType::OUT_OF_RANGE;
    }
    if (moneyStatusType == std::string_view("UNKNOWN_CURRENCY")) {
        return MoneyStatusType::UNKNOWN_CURRENCY;
    }
    if (moneyStatusType == std::string_view("MALFORMED")) {
        return MoneyStatusType::MALFORMED;
    }
    return MoneyStatusType::UNKNOWN;
}

bool getMinorUnitCount(const std::string_view currencyCode, size_t &minorUnitCount)
{
    // currencies of the ledger with their decimal places, integer data only
    static constexpr size_t currencyCount = 7;
    static constexpr std::array<std::pair<std::string_view, size_t>, currencyCount> currencyTable = {
        {{"EUR", 2}, {"USD", 2}, {"GBP", 2}, {"CHF", 2}, {"TRY", 2}, {"JPY", 0}, {"KWD", 3}}};

    // code must be in the table
    const std::array<std::pair<std::string_view, size_t>, currencyCount>::const_iterator iterator
        = std::find_if(currencyTable.cbegin(),
                       currencyTable.cend(),
                       [currencyCode](const std::pair<std::string_view, size_t> &currency) {
                           return currency.first == currencyCode;
                       });
    if (iterator == currencyTable.cend()) {
        return false;
    }

    // set the decimal places of the code
    minorUnitCount = iterator->second;

    // currency found successfully
    return true;
}

Money::Money()
    : amount(0)
    , currencyCode()
{}

Money::Money(const int64_t amount, const std::string_view currencyCode)
    : amount(amount)
    , currencyCode(currencyCode)
{}

MoneyStatusType Money::add(const Money &money, Money &sum) const
{
    // amounts of different currencies are never combined
    if (this->currencyCode != money.currencyCode) {
        return MoneyStatusType::CURRENCY_MISMATCH;
    }
    if (!this->getValid()) {
        return MoneyStatusType::UNKNOWN_CURRENCY;
    }

    // check the range before the sum is formed
    if ((money.amount > 0 && this->amount > std::numeric_limits<int64_t>::max() - money.amount)
        || (money.amount < 0 && this->amount < std::numeric_limits<int64_t>::min() - money.amount)) {
        return MoneyStatusType::OUT_OF_RANGE;
    }

    // the result may be one of the operands
    const Money result(this->amount + money.amount, this->currencyCode);
    sum = result;
    return MoneyStatusType::VALID;
}

MoneyStatusType Money::subtract(const Money &money, Money &difference) const
{
    // amounts of different currencies are never combined
    if (this->currencyCode != money.currencyCode) {
        return MoneyStatusType::CURRENCY_MISMATCH;
    }
    if (!this->getValid()) {
        return MoneyStatusType::UNKNOWN_CURRENCY;
    }

    // check the range before the difference is formed
    if ((money.amount < 0 && this->amount > std::numeric_limits<int64_t>::max() + money.amount)
        || (money.amount > 0 && this->amount < std::numeric_limits<int64_t>::min() + money.amount)) {
        return MoneyStatusType::OUT_OF_RANGE;
    }

    // the result may be one of the operands
    const Money result(this->amount - money.amount, this->currencyCode);
    difference = result;
    return MoneyStatusType::VALID;
}

MoneyStatusType Money::negate(Money &negated) const
{
    // the currency must be known
    if (!this->getValid()) {
        return MoneyStatusType::UNKNOWN_CURRENCY;
    }

    // the smallest value has no positive counterpart
    if (this->amount == std::numeric_limits<int64_t>::min()) {
        return MoneyStatusType::OUT_OF_RANGE;
    }

    // the result may be this money
    const Money result(-this->amount, this->currencyCode);
    negated = result;
    return MoneyStatusType::VALID;
}

int64_t Money::getAmount() const
{
    // expose the amount in minor units
    return this->amount;
}

std::string Money::getCurrencyCode() const
{
    // expose the currency code
    return this->currencyCode;
}

bool Money::getValid() const
{
    // the currency code must be in the table
    size_t minorUnitCount = 0;
    return getMinorUnitCount(this->currencyCode, minorUnitCount);
}

bool Money::getEqual(const Money &money) const
{
    // value and currency must match
    return this->amount == money.amount && this->currencyCode == money.currencyCode;
}

std::string Money::getText() const
{
    // decimal places of the currency, none for an unknown currency
    size_t minorUnitCount = 0;
    [[maybe_unused]] const bool currencyKnown = getMinorUnitCount(this->currencyCode,
                                                                  minorUnitCount);

    // take the magnitude in unsigned numbers, the smallest value has no positive counterpart
    const uint64_t magnitude = this->amount < 0
                                   ? static_cast<uint64_t>(0) - static_cast<uint64_t>(this->amount)
                                   : static_cast<uint64_t>(this->amount);
    const uint64_t power = getPowerOfTen(minorUnitCount);

    // sign and whole part
    std::string text;
    if (this->amount < 0) {
        text.push_back('-');
    }
    text += std::to_string(magnitude / power);

    // decimal places padded with zeros
    if (minorUnitCount > 0) {
        const std::string fraction = std::to_string(magnitude % power);
        text.push_back('.');
        text.append(minorUnitCount - fraction.size(), '0');
        text += fraction;
    }

    // currency code
    if (!this->currencyCode.empty()) {
        text.push_back(' ');
        text += this->currencyCode;
    }
    return text;
}

std::vector<uint8_t> Money::getBytes() const
{
    // money of an unknown currency has no extension
    if (!this->getValid()) {
        return {};
    }

    // amount big-endian
    static constexpr size_t byteShift = 8; // bits of one byte
    std::vector<uint8_t> bytes;
    bytes.reserve(LedgerDefinitions::MONEY_SIZE);
    const uint64_t pattern = static_cast<uint64_t>(this->amount);
    for (size_t index = 0; index < sizeof(int64_t); ++index) {
        const size_t shift = (sizeof(int64_t) - 1 - index) * byteShift;
        bytes.push_back(static_cast<uint8_t>((pattern >> shift) & 0xFF));
    }

    // then the three letters
    bytes.insert(bytes.end(), this->currencyCode.cbegin(), this->currencyCode.cend());
    return bytes;
}

MoneyStatusType readMoney(const uint8_t *data, const size_t size, Money &money)
{
    // bytes must exist
    if (data == nullptr) {
        return MoneyStatusType::MALFORMED;
    }

    // size must be the amount and the code
    if (size != LedgerDefinitions::MONEY_SIZE) {
        return MoneyStatusType::MALFORMED;
    }

    // the code is three uppercase letters
    std::string currencyCode;
    for (size_t index = sizeof(int64_t); index < size; ++index) {
        if (!getUppercaseLetter(data[index])) {
            return MoneyStatusType::MALFORMED;
        }
        currencyCode.push_back(static_cast<char>(data[index]));
    }

    // and a code of the table
    size_t minorUnitCount = 0;
    if (!getMinorUnitCount(currencyCode, minorUnitCount)) {
        return MoneyStatusType::UNKNOWN_CURRENCY;
    }

    // amount from big-endian bytes, two's complement
    static constexpr size_t byteShift = 8; // bits of one byte
    uint64_t pattern = 0;
    for (size_t index = 0; index < sizeof(int64_t); ++index) {
        pattern = (pattern << byteShift) | data[index];
    }
    const int64_t amount = pattern > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())
                               ? -static_cast<int64_t>(~pattern) - 1
                               : static_cast<int64_t>(pattern);

    // keep the money
    const Money result(amount, currencyCode);
    money = result;
    return MoneyStatusType::VALID;
}

} // namespace netcom::Money
