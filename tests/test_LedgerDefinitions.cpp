#include <cstddef>
#include <cstdint>

#include <catch2/catch_all.hpp>

#include "../apps/ledger/include/LedgerDefinitions.h"
#include "../apps/ledger/include/LedgerSettings.h"

using namespace netcom;

class TestLedgerDefinitions
{
public:
    /*
     * Ledger definitions test fixture.
     */
    TestLedgerDefinitions() = default;
    ~TestLedgerDefinitions() = default;

    // delete copy and move operators
    TestLedgerDefinitions(const TestLedgerDefinitions &other) = delete;
    TestLedgerDefinitions &operator=(const TestLedgerDefinitions &other) = delete;
    TestLedgerDefinitions(TestLedgerDefinitions &&other) noexcept = delete;
    TestLedgerDefinitions &operator=(TestLedgerDefinitions &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Ledger message type can be converted to integer",
                 "[LedgerDefinitions][fromLedgerMessageType]")
{
    // check every value by its number
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(LedgerDefinitions::LedgerMessageType::UNKNOWN)
            == 0x0000);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST)
            == 0x0101);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::LOGIN_RESPONSE)
            == 0x0102);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST)
            == 0x0103);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST)
            == 0x0105);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST)
            == 0x0107);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST)
            == 0x0109);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE)
            == 0x010A);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST)
            == 0x010B);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE)
            == 0x010C);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST)
            == 0x010D);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE)
            == 0x010E);
    REQUIRE(
        LedgerDefinitions::fromLedgerMessageType(LedgerDefinitions::LedgerMessageType::HOLD_REQUEST)
        == 0x010F);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::CREDIT_REQUEST)
            == 0x0111);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST)
            == 0x0113);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST)
            == 0x0115);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST)
            == 0x0117);
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE)
            == 0x0118);
    REQUIRE(
        LedgerDefinitions::fromLedgerMessageType(LedgerDefinitions::LedgerMessageType::AUDIT_RECORD)
        == 0x0119);
    REQUIRE(
        LedgerDefinitions::fromLedgerMessageType(LedgerDefinitions::LedgerMessageType::AUDIT_HEAD)
        == 0x011A);
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Ledger message type can be converted from integer",
                 "[LedgerDefinitions][toLedgerMessageType]")
{
    // check every number
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0000)
            == LedgerDefinitions::LedgerMessageType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0101)
            == LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0102)
            == LedgerDefinitions::LedgerMessageType::LOGIN_RESPONSE);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0103)
            == LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0105)
            == LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0107)
            == LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0109)
            == LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x010A)
            == LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x010B)
            == LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x010C)
            == LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x010D)
            == LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x010E)
            == LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x010F)
            == LedgerDefinitions::LedgerMessageType::HOLD_REQUEST);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0111)
            == LedgerDefinitions::LedgerMessageType::CREDIT_REQUEST);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0113)
            == LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0115)
            == LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0117)
            == LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0118)
            == LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0119)
            == LedgerDefinitions::LedgerMessageType::AUDIT_RECORD);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x011A)
            == LedgerDefinitions::LedgerMessageType::AUDIT_HEAD);

    // check the reserved numbers of the range and numbers outside it
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x00FF)
            == LedgerDefinitions::LedgerMessageType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0100)
            == LedgerDefinitions::LedgerMessageType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0104)
            == LedgerDefinitions::LedgerMessageType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0106)
            == LedgerDefinitions::LedgerMessageType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0108)
            == LedgerDefinitions::LedgerMessageType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0110)
            == LedgerDefinitions::LedgerMessageType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0112)
            == LedgerDefinitions::LedgerMessageType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0114)
            == LedgerDefinitions::LedgerMessageType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0116)
            == LedgerDefinitions::LedgerMessageType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x011B)
            == LedgerDefinitions::LedgerMessageType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x01FF)
            == LedgerDefinitions::LedgerMessageType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0x0200)
            == LedgerDefinitions::LedgerMessageType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerMessageType(0xFFFF)
            == LedgerDefinitions::LedgerMessageType::UNKNOWN);
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Ledger message type can be shown as text",
                 "[LedgerDefinitions][getLedgerMessageTypeText]")
{
    // check every value by its name
    REQUIRE(
        LedgerDefinitions::getLedgerMessageTypeText(LedgerDefinitions::LedgerMessageType::UNKNOWN)
        == "UNKNOWN");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST)
            == "LOGIN_REQUEST");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::LOGIN_RESPONSE)
            == "LOGIN_RESPONSE");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST)
            == "OPEN_ACCOUNT_REQUEST");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST)
            == "DEPOSIT_REQUEST");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST)
            == "WITHDRAW_REQUEST");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST)
            == "TRANSFER_REQUEST");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE)
            == "ENTRY_RESPONSE");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST)
            == "BALANCE_REQUEST");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE)
            == "BALANCE_RESPONSE");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST)
            == "STATEMENT_REQUEST");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE)
            == "STATEMENT_RESPONSE");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::HOLD_REQUEST)
            == "HOLD_REQUEST");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::CREDIT_REQUEST)
            == "CREDIT_REQUEST");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST)
            == "SETTLE_REQUEST");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST)
            == "REVERSE_REQUEST");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST)
            == "AUDIT_RANGE_REQUEST");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE)
            == "AUDIT_RANGE_RESPONSE");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::AUDIT_RECORD)
            == "AUDIT_RECORD");
    REQUIRE(LedgerDefinitions::getLedgerMessageTypeText(
                LedgerDefinitions::LedgerMessageType::AUDIT_HEAD)
            == "AUDIT_HEAD");

    // check a number outside the enum
    REQUIRE(
        LedgerDefinitions::getLedgerMessageTypeText(LedgerDefinitions::toLedgerMessageType(0xFFFF))
        == "UNKNOWN");
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Ledger message types stay in the range of the ledger",
                 "[LedgerDefinitions][testLedgerMessageTypeRange]")
{
    // check the lowest and the highest ledger message type against the range
    REQUIRE(LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST)
            >= LedgerDefinitions::FIRST_LEDGER_MESSAGE_TYPE);
    REQUIRE(
        LedgerDefinitions::fromLedgerMessageType(LedgerDefinitions::LedgerMessageType::AUDIT_HEAD)
        <= LedgerDefinitions::LAST_LEDGER_MESSAGE_TYPE);

    // check the range against the numbers of docs/PROTOCOL.md section 10
    REQUIRE(LedgerDefinitions::FIRST_LEDGER_MESSAGE_TYPE == 0x0100);
    REQUIRE(LedgerDefinitions::LAST_LEDGER_MESSAGE_TYPE == 0x01FF);
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Ledger status type can be converted to integer",
                 "[LedgerDefinitions][fromLedgerStatusType]")
{
    // check every value by its number
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(LedgerDefinitions::LedgerStatusType::UNKNOWN)
            == 0);
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(LedgerDefinitions::LedgerStatusType::ACCEPTED)
            == 1);
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(
                LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS)
            == 2);
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(
                LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT)
            == 3);
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(
                LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST)
            == 4);
    REQUIRE(
        LedgerDefinitions::fromLedgerStatusType(LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED)
        == 5);
    REQUIRE(
        LedgerDefinitions::fromLedgerStatusType(LedgerDefinitions::LedgerStatusType::STORAGE_FULL)
        == 6);
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(
                LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH)
            == 7);
    REQUIRE(
        LedgerDefinitions::fromLedgerStatusType(LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT)
        == 8);
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(
                LedgerDefinitions::LedgerStatusType::AMOUNT_OVERFLOW)
            == 9);
    REQUIRE(
        LedgerDefinitions::fromLedgerStatusType(LedgerDefinitions::LedgerStatusType::ACCOUNT_EXISTS)
        == 10);
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(
                LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME)
            == 11);
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(
                LedgerDefinitions::LedgerStatusType::UNKNOWN_CURRENCY)
            == 12);
    REQUIRE(
        LedgerDefinitions::fromLedgerStatusType(LedgerDefinitions::LedgerStatusType::STALE_REQUEST)
        == 13);
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(
                LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED)
            == 14);
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(
                LedgerDefinitions::LedgerStatusType::SESSION_EXPIRED)
            == 15);
    REQUIRE(
        LedgerDefinitions::fromLedgerStatusType(LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED)
        == 16);
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(
                LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS)
            == 17);
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(LedgerDefinitions::LedgerStatusType::WRONG_SHARD)
            == 18);
    REQUIRE(
        LedgerDefinitions::fromLedgerStatusType(LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND)
        == 19);
    REQUIRE(
        LedgerDefinitions::fromLedgerStatusType(LedgerDefinitions::LedgerStatusType::STORAGE_FAILED)
        == 20);
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(LedgerDefinitions::LedgerStatusType::BUSY)
            == 21);
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(
                LedgerDefinitions::LedgerStatusType::INVALID_REQUEST)
            == 22);
    REQUIRE(
        LedgerDefinitions::fromLedgerStatusType(LedgerDefinitions::LedgerStatusType::SAME_ACCOUNT)
        == 23);
    REQUIRE(LedgerDefinitions::fromLedgerStatusType(
                LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN)
            == 24);
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Ledger status type can be converted from integer",
                 "[LedgerDefinitions][toLedgerStatusType]")
{
    // check every number
    REQUIRE(LedgerDefinitions::toLedgerStatusType(0)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(1)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(2)
            == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(3)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(4)
            == LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(5)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(6)
            == LedgerDefinitions::LedgerStatusType::STORAGE_FULL);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(7)
            == LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(8)
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(9)
            == LedgerDefinitions::LedgerStatusType::AMOUNT_OVERFLOW);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(10)
            == LedgerDefinitions::LedgerStatusType::ACCOUNT_EXISTS);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(11)
            == LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(12)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_CURRENCY);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(13)
            == LedgerDefinitions::LedgerStatusType::STALE_REQUEST);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(14)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(15)
            == LedgerDefinitions::LedgerStatusType::SESSION_EXPIRED);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(16)
            == LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(17)
            == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(18)
            == LedgerDefinitions::LedgerStatusType::WRONG_SHARD);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(19)
            == LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(20)
            == LedgerDefinitions::LedgerStatusType::STORAGE_FAILED);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(21) == LedgerDefinitions::LedgerStatusType::BUSY);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(22)
            == LedgerDefinitions::LedgerStatusType::INVALID_REQUEST);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(23)
            == LedgerDefinitions::LedgerStatusType::SAME_ACCOUNT);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(24)
            == LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN);

    // check numbers that name no value
    REQUIRE(LedgerDefinitions::toLedgerStatusType(25)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(26)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerStatusType(255)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Ledger status type can be shown as text",
                 "[LedgerDefinitions][getLedgerStatusTypeText]")
{
    // check every value by its name
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(LedgerDefinitions::LedgerStatusType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(LedgerDefinitions::LedgerStatusType::ACCEPTED)
            == "ACCEPTED");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS)
            == "INSUFFICIENT_FUNDS");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT)
            == "UNKNOWN_ACCOUNT");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST)
            == "DUPLICATE_REQUEST");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED)
            == "NOT_AUTHORISED");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::STORAGE_FULL)
            == "STORAGE_FULL");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH)
            == "CURRENCY_MISMATCH");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT)
            == "INVALID_AMOUNT");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::AMOUNT_OVERFLOW)
            == "AMOUNT_OVERFLOW");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::ACCOUNT_EXISTS)
            == "ACCOUNT_EXISTS");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME)
            == "INVALID_ACCOUNT_NAME");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::UNKNOWN_CURRENCY)
            == "UNKNOWN_CURRENCY");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::STALE_REQUEST)
            == "STALE_REQUEST");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED)
            == "NOT_AUTHENTICATED");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::SESSION_EXPIRED)
            == "SESSION_EXPIRED");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED)
            == "ACCOUNT_LOCKED");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS)
            == "INVALID_CREDENTIALS");
    REQUIRE(
        LedgerDefinitions::getLedgerStatusTypeText(LedgerDefinitions::LedgerStatusType::WRONG_SHARD)
        == "WRONG_SHARD");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND)
            == "HOLD_NOT_FOUND");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::STORAGE_FAILED)
            == "STORAGE_FAILED");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(LedgerDefinitions::LedgerStatusType::BUSY)
            == "BUSY");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::INVALID_REQUEST)
            == "INVALID_REQUEST");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::SAME_ACCOUNT)
            == "SAME_ACCOUNT");
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(
                LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN)
            == "OUTCOME_UNKNOWN");

    // check a number outside the enum
    REQUIRE(LedgerDefinitions::getLedgerStatusTypeText(LedgerDefinitions::toLedgerStatusType(255))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Ledger status type is transient only for the statuses of a retry",
                 "[LedgerDefinitions][getStatusTransient]")
{
    // check the statuses that a retry with the same request key may turn into success
    REQUIRE(
        LedgerDefinitions::getStatusTransient(LedgerDefinitions::LedgerStatusType::STORAGE_FULL));
    REQUIRE(
        LedgerDefinitions::getStatusTransient(LedgerDefinitions::LedgerStatusType::STORAGE_FAILED));
    REQUIRE(LedgerDefinitions::getStatusTransient(LedgerDefinitions::LedgerStatusType::BUSY));
    REQUIRE(LedgerDefinitions::getStatusTransient(
        LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN));

    // check every other status
    REQUIRE_FALSE(
        LedgerDefinitions::getStatusTransient(LedgerDefinitions::LedgerStatusType::UNKNOWN));
    REQUIRE_FALSE(
        LedgerDefinitions::getStatusTransient(LedgerDefinitions::LedgerStatusType::ACCEPTED));
    REQUIRE_FALSE(LedgerDefinitions::getStatusTransient(
        LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS));
    REQUIRE_FALSE(LedgerDefinitions::getStatusTransient(
        LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT));
    REQUIRE_FALSE(LedgerDefinitions::getStatusTransient(
        LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST));
    REQUIRE_FALSE(
        LedgerDefinitions::getStatusTransient(LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED));
    REQUIRE_FALSE(LedgerDefinitions::getStatusTransient(
        LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH));
    REQUIRE_FALSE(
        LedgerDefinitions::getStatusTransient(LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT));
    REQUIRE_FALSE(LedgerDefinitions::getStatusTransient(
        LedgerDefinitions::LedgerStatusType::AMOUNT_OVERFLOW));
    REQUIRE_FALSE(
        LedgerDefinitions::getStatusTransient(LedgerDefinitions::LedgerStatusType::ACCOUNT_EXISTS));
    REQUIRE_FALSE(LedgerDefinitions::getStatusTransient(
        LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME));
    REQUIRE_FALSE(LedgerDefinitions::getStatusTransient(
        LedgerDefinitions::LedgerStatusType::UNKNOWN_CURRENCY));
    REQUIRE_FALSE(
        LedgerDefinitions::getStatusTransient(LedgerDefinitions::LedgerStatusType::STALE_REQUEST));
    REQUIRE_FALSE(LedgerDefinitions::getStatusTransient(
        LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED));
    REQUIRE_FALSE(LedgerDefinitions::getStatusTransient(
        LedgerDefinitions::LedgerStatusType::SESSION_EXPIRED));
    REQUIRE_FALSE(
        LedgerDefinitions::getStatusTransient(LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED));
    REQUIRE_FALSE(LedgerDefinitions::getStatusTransient(
        LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS));
    REQUIRE_FALSE(
        LedgerDefinitions::getStatusTransient(LedgerDefinitions::LedgerStatusType::WRONG_SHARD));
    REQUIRE_FALSE(
        LedgerDefinitions::getStatusTransient(LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND));
    REQUIRE_FALSE(LedgerDefinitions::getStatusTransient(
        LedgerDefinitions::LedgerStatusType::INVALID_REQUEST));
    REQUIRE_FALSE(
        LedgerDefinitions::getStatusTransient(LedgerDefinitions::LedgerStatusType::SAME_ACCOUNT));
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Entry kind type can be converted to integer",
                 "[LedgerDefinitions][fromEntryKindType]")
{
    // check every value by its number
    REQUIRE(LedgerDefinitions::fromEntryKindType(LedgerDefinitions::EntryKindType::UNKNOWN) == 0);
    REQUIRE(LedgerDefinitions::fromEntryKindType(LedgerDefinitions::EntryKindType::OPEN) == 1);
    REQUIRE(LedgerDefinitions::fromEntryKindType(LedgerDefinitions::EntryKindType::DEPOSIT) == 2);
    REQUIRE(LedgerDefinitions::fromEntryKindType(LedgerDefinitions::EntryKindType::WITHDRAWAL) == 3);
    REQUIRE(LedgerDefinitions::fromEntryKindType(LedgerDefinitions::EntryKindType::TRANSFER) == 4);
    REQUIRE(LedgerDefinitions::fromEntryKindType(LedgerDefinitions::EntryKindType::HOLD) == 5);
    REQUIRE(LedgerDefinitions::fromEntryKindType(LedgerDefinitions::EntryKindType::CREDIT) == 6);
    REQUIRE(LedgerDefinitions::fromEntryKindType(LedgerDefinitions::EntryKindType::SETTLE) == 7);
    REQUIRE(LedgerDefinitions::fromEntryKindType(LedgerDefinitions::EntryKindType::RELEASE) == 8);
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Entry kind type can be converted from integer",
                 "[LedgerDefinitions][toEntryKindType]")
{
    // check every number
    REQUIRE(LedgerDefinitions::toEntryKindType(0) == LedgerDefinitions::EntryKindType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toEntryKindType(1) == LedgerDefinitions::EntryKindType::OPEN);
    REQUIRE(LedgerDefinitions::toEntryKindType(2) == LedgerDefinitions::EntryKindType::DEPOSIT);
    REQUIRE(LedgerDefinitions::toEntryKindType(3) == LedgerDefinitions::EntryKindType::WITHDRAWAL);
    REQUIRE(LedgerDefinitions::toEntryKindType(4) == LedgerDefinitions::EntryKindType::TRANSFER);
    REQUIRE(LedgerDefinitions::toEntryKindType(5) == LedgerDefinitions::EntryKindType::HOLD);
    REQUIRE(LedgerDefinitions::toEntryKindType(6) == LedgerDefinitions::EntryKindType::CREDIT);
    REQUIRE(LedgerDefinitions::toEntryKindType(7) == LedgerDefinitions::EntryKindType::SETTLE);
    REQUIRE(LedgerDefinitions::toEntryKindType(8) == LedgerDefinitions::EntryKindType::RELEASE);

    // check numbers that name no value
    REQUIRE(LedgerDefinitions::toEntryKindType(9) == LedgerDefinitions::EntryKindType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toEntryKindType(10) == LedgerDefinitions::EntryKindType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toEntryKindType(255) == LedgerDefinitions::EntryKindType::UNKNOWN);
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Entry kind type can be shown as text",
                 "[LedgerDefinitions][getEntryKindTypeText]")
{
    // check every value by its name
    REQUIRE(LedgerDefinitions::getEntryKindTypeText(LedgerDefinitions::EntryKindType::UNKNOWN)
            == "unknown");
    REQUIRE(LedgerDefinitions::getEntryKindTypeText(LedgerDefinitions::EntryKindType::OPEN)
            == "open");
    REQUIRE(LedgerDefinitions::getEntryKindTypeText(LedgerDefinitions::EntryKindType::DEPOSIT)
            == "deposit");
    REQUIRE(LedgerDefinitions::getEntryKindTypeText(LedgerDefinitions::EntryKindType::WITHDRAWAL)
            == "withdrawal");
    REQUIRE(LedgerDefinitions::getEntryKindTypeText(LedgerDefinitions::EntryKindType::TRANSFER)
            == "transfer");
    REQUIRE(LedgerDefinitions::getEntryKindTypeText(LedgerDefinitions::EntryKindType::HOLD)
            == "hold");
    REQUIRE(LedgerDefinitions::getEntryKindTypeText(LedgerDefinitions::EntryKindType::CREDIT)
            == "credit");
    REQUIRE(LedgerDefinitions::getEntryKindTypeText(LedgerDefinitions::EntryKindType::SETTLE)
            == "settle");
    REQUIRE(LedgerDefinitions::getEntryKindTypeText(LedgerDefinitions::EntryKindType::RELEASE)
            == "release");

    // check a number outside the enum
    REQUIRE(LedgerDefinitions::getEntryKindTypeText(LedgerDefinitions::toEntryKindType(255))
            == "unknown");
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Account kind type can be converted to integer",
                 "[LedgerDefinitions][fromAccountKindType]")
{
    // check every value by its number
    REQUIRE(LedgerDefinitions::fromAccountKindType(LedgerDefinitions::AccountKindType::UNKNOWN)
            == 0);
    REQUIRE(LedgerDefinitions::fromAccountKindType(LedgerDefinitions::AccountKindType::CUSTOMER)
            == 1);
    REQUIRE(LedgerDefinitions::fromAccountKindType(LedgerDefinitions::AccountKindType::EXTERNAL)
            == 2);
    REQUIRE(LedgerDefinitions::fromAccountKindType(LedgerDefinitions::AccountKindType::CLEARING)
            == 3);
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Account kind type can be converted from integer",
                 "[LedgerDefinitions][toAccountKindType]")
{
    // check every number
    REQUIRE(LedgerDefinitions::toAccountKindType(0) == LedgerDefinitions::AccountKindType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toAccountKindType(1) == LedgerDefinitions::AccountKindType::CUSTOMER);
    REQUIRE(LedgerDefinitions::toAccountKindType(2) == LedgerDefinitions::AccountKindType::EXTERNAL);
    REQUIRE(LedgerDefinitions::toAccountKindType(3) == LedgerDefinitions::AccountKindType::CLEARING);

    // check numbers that name no value
    REQUIRE(LedgerDefinitions::toAccountKindType(4) == LedgerDefinitions::AccountKindType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toAccountKindType(5) == LedgerDefinitions::AccountKindType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toAccountKindType(255)
            == LedgerDefinitions::AccountKindType::UNKNOWN);
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Ledger role type can be converted to string",
                 "[LedgerDefinitions][fromLedgerRoleType]")
{
    // check every value by its name
    REQUIRE(LedgerDefinitions::fromLedgerRoleType(LedgerDefinitions::LedgerRoleType::UNKNOWN)
            == "unknown");
    REQUIRE(LedgerDefinitions::fromLedgerRoleType(LedgerDefinitions::LedgerRoleType::CLIENT)
            == "client");
    REQUIRE(LedgerDefinitions::fromLedgerRoleType(LedgerDefinitions::LedgerRoleType::AUDITOR)
            == "auditor");
    REQUIRE(LedgerDefinitions::fromLedgerRoleType(LedgerDefinitions::LedgerRoleType::CLEARING)
            == "clearing");

    // check a value outside the enum
    REQUIRE(
        LedgerDefinitions::fromLedgerRoleType(static_cast<LedgerDefinitions::LedgerRoleType>(0xFF))
        == "unknown");
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Ledger role type can be converted from string",
                 "[LedgerDefinitions][toLedgerRoleType]")
{
    // check every name of the access list
    REQUIRE(LedgerDefinitions::toLedgerRoleType("client")
            == LedgerDefinitions::LedgerRoleType::CLIENT);
    REQUIRE(LedgerDefinitions::toLedgerRoleType("auditor")
            == LedgerDefinitions::LedgerRoleType::AUDITOR);
    REQUIRE(LedgerDefinitions::toLedgerRoleType("clearing")
            == LedgerDefinitions::LedgerRoleType::CLEARING);

    // check texts that name no value, the access list writes the roles in lower case
    REQUIRE(LedgerDefinitions::toLedgerRoleType("") == LedgerDefinitions::LedgerRoleType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerRoleType("unknown")
            == LedgerDefinitions::LedgerRoleType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerRoleType("CLIENT")
            == LedgerDefinitions::LedgerRoleType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerRoleType("client ")
            == LedgerDefinitions::LedgerRoleType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerRoleType("root")
            == LedgerDefinitions::LedgerRoleType::UNKNOWN);
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Synchronous type can be converted to string",
                 "[LedgerDefinitions][fromSynchronousType]")
{
    // check every value by its name
    REQUIRE(LedgerDefinitions::fromSynchronousType(LedgerDefinitions::SynchronousType::UNKNOWN)
            == "unknown");
    REQUIRE(LedgerDefinitions::fromSynchronousType(LedgerDefinitions::SynchronousType::NORMAL)
            == "normal");
    REQUIRE(LedgerDefinitions::fromSynchronousType(LedgerDefinitions::SynchronousType::FULL)
            == "full");

    // check a value outside the enum
    REQUIRE(LedgerDefinitions::fromSynchronousType(
                static_cast<LedgerDefinitions::SynchronousType>(0xFF))
            == "unknown");
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Synchronous type can be converted from string",
                 "[LedgerDefinitions][toSynchronousType]")
{
    // check every name of the command line
    REQUIRE(LedgerDefinitions::toSynchronousType("normal")
            == LedgerDefinitions::SynchronousType::NORMAL);
    REQUIRE(LedgerDefinitions::toSynchronousType("full")
            == LedgerDefinitions::SynchronousType::FULL);

    // check texts that name no value, off is no mode of the ledger
    REQUIRE(LedgerDefinitions::toSynchronousType("") == LedgerDefinitions::SynchronousType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toSynchronousType("unknown")
            == LedgerDefinitions::SynchronousType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toSynchronousType("FULL")
            == LedgerDefinitions::SynchronousType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toSynchronousType("off")
            == LedgerDefinitions::SynchronousType::UNKNOWN);
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Ledger record type can be converted to integer",
                 "[LedgerDefinitions][fromLedgerRecordType]")
{
    // check every value by its number
    REQUIRE(LedgerDefinitions::fromLedgerRecordType(LedgerDefinitions::LedgerRecordType::UNKNOWN)
            == 0);
    REQUIRE(
        LedgerDefinitions::fromLedgerRecordType(LedgerDefinitions::LedgerRecordType::AUDIT_RECORD)
        == 1);
    REQUIRE(LedgerDefinitions::fromLedgerRecordType(LedgerDefinitions::LedgerRecordType::SAGA_STATE)
            == 2);
    REQUIRE(LedgerDefinitions::fromLedgerRecordType(
                LedgerDefinitions::LedgerRecordType::FORWARD_ACKNOWLEDGED)
            == 3);
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Ledger record type can be converted from integer",
                 "[LedgerDefinitions][toLedgerRecordType]")
{
    // check every number
    REQUIRE(LedgerDefinitions::toLedgerRecordType(0)
            == LedgerDefinitions::LedgerRecordType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerRecordType(1)
            == LedgerDefinitions::LedgerRecordType::AUDIT_RECORD);
    REQUIRE(LedgerDefinitions::toLedgerRecordType(2)
            == LedgerDefinitions::LedgerRecordType::SAGA_STATE);
    REQUIRE(LedgerDefinitions::toLedgerRecordType(3)
            == LedgerDefinitions::LedgerRecordType::FORWARD_ACKNOWLEDGED);

    // check numbers that name no value
    REQUIRE(LedgerDefinitions::toLedgerRecordType(4)
            == LedgerDefinitions::LedgerRecordType::UNKNOWN);
    REQUIRE(LedgerDefinitions::toLedgerRecordType(0xFFFF)
            == LedgerDefinitions::LedgerRecordType::UNKNOWN);
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Ledger sizes match the protocol",
                 "[LedgerDefinitions][testSizes]")
{
    // check the keys, the hashes and money against section 10
    REQUIRE(LedgerDefinitions::REQUEST_KEY_SIZE == static_cast<size_t>(16));
    REQUIRE(LedgerDefinitions::HOLD_KEY_SIZE == static_cast<size_t>(16));
    REQUIRE(LedgerDefinitions::HASH_SIZE == static_cast<size_t>(32));
    REQUIRE(LedgerDefinitions::CURRENCY_CODE_SIZE == static_cast<size_t>(3));
    REQUIRE(LedgerDefinitions::MONEY_SIZE == static_cast<size_t>(11));
    REQUIRE(LedgerDefinitions::SESSION_KEY_SIZE == static_cast<size_t>(32));

    // check the texts of the scope and the audit topic
    REQUIRE(LedgerDefinitions::INSECURE_SCOPE == "insecure");
    REQUIRE(LedgerDefinitions::AUDIT_TOPIC_PREFIX == "audit/");
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Ledger field counts match the protocol",
                 "[LedgerDefinitions][testFieldCounts]")
{
    // check every array of the table of section 10
    REQUIRE(LedgerDefinitions::LOGIN_REQUEST_FIELD_COUNT == static_cast<size_t>(2));
    REQUIRE(LedgerDefinitions::LOGIN_RESPONSE_FIELD_COUNT == static_cast<size_t>(3));
    REQUIRE(LedgerDefinitions::OPEN_ACCOUNT_REQUEST_FIELD_COUNT == static_cast<size_t>(4));
    REQUIRE(LedgerDefinitions::DEPOSIT_REQUEST_FIELD_COUNT == static_cast<size_t>(4));
    REQUIRE(LedgerDefinitions::WITHDRAW_REQUEST_FIELD_COUNT == static_cast<size_t>(4));
    REQUIRE(LedgerDefinitions::TRANSFER_REQUEST_FIELD_COUNT == static_cast<size_t>(5));
    REQUIRE(LedgerDefinitions::ENTRY_RESPONSE_FIELD_COUNT == static_cast<size_t>(3));
    REQUIRE(LedgerDefinitions::BALANCE_REQUEST_FIELD_COUNT == static_cast<size_t>(2));
    REQUIRE(LedgerDefinitions::BALANCE_RESPONSE_FIELD_COUNT == static_cast<size_t>(3));
    REQUIRE(LedgerDefinitions::STATEMENT_REQUEST_FIELD_COUNT == static_cast<size_t>(4));
    REQUIRE(LedgerDefinitions::STATEMENT_RESPONSE_FIELD_COUNT == static_cast<size_t>(3));
    REQUIRE(LedgerDefinitions::STATEMENT_LINE_FIELD_COUNT == static_cast<size_t>(5));
    REQUIRE(LedgerDefinitions::HOLD_REQUEST_FIELD_COUNT == static_cast<size_t>(5));
    REQUIRE(LedgerDefinitions::CREDIT_REQUEST_FIELD_COUNT == static_cast<size_t>(4));
    REQUIRE(LedgerDefinitions::SETTLE_REQUEST_FIELD_COUNT == static_cast<size_t>(2));
    REQUIRE(LedgerDefinitions::REVERSE_REQUEST_FIELD_COUNT == static_cast<size_t>(2));
    REQUIRE(LedgerDefinitions::AUDIT_RANGE_REQUEST_FIELD_COUNT == static_cast<size_t>(2));
    REQUIRE(LedgerDefinitions::AUDIT_RANGE_RESPONSE_FIELD_COUNT == static_cast<size_t>(3));
    REQUIRE(LedgerDefinitions::AUDIT_ENTRY_FIELD_COUNT == static_cast<size_t>(13));
    REQUIRE(LedgerDefinitions::POSTING_FIELD_COUNT == static_cast<size_t>(2));
    REQUIRE(LedgerDefinitions::AUDIT_RECORD_FIELD_COUNT == static_cast<size_t>(2));
    REQUIRE(LedgerDefinitions::AUDIT_HEAD_FIELD_COUNT == static_cast<size_t>(3));
}

TEST_CASE_METHOD(TestLedgerDefinitions,
                 "Ledger message limits match the protocol",
                 "[LedgerDefinitions][testMessageLimits]")
{
    // check the limits that the decoders check the fields against
    REQUIRE(LedgerSettings::MAXIMUM_TOKEN_SIZE == static_cast<size_t>(512));
    REQUIRE(LedgerSettings::MAXIMUM_ACCOUNT_NAME_LENGTH == static_cast<size_t>(32));
    REQUIRE(LedgerSettings::MAXIMUM_USER_NAME_LENGTH == static_cast<size_t>(32));
    REQUIRE(LedgerSettings::MAXIMUM_PASSWORD_LENGTH == static_cast<size_t>(128));
    REQUIRE(LedgerSettings::MAXIMUM_STATEMENT_LINE_COUNT == static_cast<size_t>(100));
    REQUIRE(LedgerSettings::MAXIMUM_AUDIT_RANGE_COUNT == static_cast<size_t>(64));
}
