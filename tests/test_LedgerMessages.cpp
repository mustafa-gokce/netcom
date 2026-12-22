#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/ledger/include/LedgerMessages.h"
#include "../apps/ledger/include/LedgerSettings.h"
#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../message/include/Envelope.h"
#include "../message/include/MessageWriter.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestLedgerMessages
{
public:
    /*
     * Ledger messages test fixture.
     */
    TestLedgerMessages() = default;
    ~TestLedgerMessages() = default;

    /*
     * Read a file into bytes.
     * Get false when the file can not be opened.
     */
    [[nodiscard]] static bool readFile(const std::string &path, std::vector<uint8_t> &content)
    {
        // file must be opened
        std::ifstream file(path, std::ios::in | std::ios::binary);
        if (!file.is_open()) {
            return false;
        }

        // read all bytes
        content.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());

        // file read successfully
        return true;
    }

    /*
     * Read a file of the source tree that tools/ledger_reference.py wrote, get empty bytes when it is missing.
     * The copy that CMake put next to the test executable is tried first for the golden files.
     */
    [[nodiscard]] static std::vector<uint8_t> readSourceFile(const std::string &relativePath)
    {
        // try the copy next to the test executable, then the source tree next to this file
        std::vector<uint8_t> content;
        if (readFile(relativePath, content)) {
            return content;
        }
        const std::string sourcePath = __FILE__;
        const std::string sourceDirectory = sourcePath.substr(0, sourcePath.find_last_of("/\\") + 1);
        if (readFile(sourceDirectory + "../" + relativePath, content)) {
            return content;
        }

        // file is missing
        return std::vector<uint8_t>();
    }

    /*
     * Get bytes as hex text, so a report of a failed comparison stays readable.
     */
    [[nodiscard]] static std::string getHex(const std::vector<uint8_t> &bytes)
    {
        // expose the text
        return Utils::getHexText(bytes.data(), bytes.size());
    }

    /*
     * Read a golden file, the body of a message.
     */
    [[nodiscard]] static std::vector<uint8_t> readGoldenFile(const std::string &name)
    {
        // golden files hold the bodies of the messages
        return readSourceFile("tests/test_data/ledger/" + name + ".msgpack");
    }

    /*
     * Read a seed of the fuzz corpus: the message type in two bytes, then the body.
     */
    [[nodiscard]] static std::vector<uint8_t> readSeedFile(const std::string &name)
    {
        // seeds are not copied by CMake
        return readSourceFile("fuzz/corpus/ledger_messages/" + name + ".bin");
    }

    /*
     * Get the name of the account of the golden files.
     */
    [[nodiscard]] static std::string getAliceName()
    {
        // first account of the examples
        return "alice-main";
    }

    /*
     * Get the name of the second account of the golden files.
     */
    [[nodiscard]] static std::string getBobName()
    {
        // second account of the examples
        return "bob-main";
    }

    /*
     * Get the bytes 1 to 16 of the request key of the golden files.
     */
    [[nodiscard]] static std::vector<uint8_t> getRequestKey()
    {
        // one counting sequence of bytes
        std::vector<uint8_t> key;
        for (uint8_t value = 0x01; value <= 0x10; ++value) {
            key.push_back(value);
        }
        return key;
    }

    /*
     * Get the bytes 0x11 to 0x20 of the hold key of the golden files.
     */
    [[nodiscard]] static std::vector<uint8_t> getHoldKey()
    {
        // one counting sequence of bytes
        std::vector<uint8_t> key;
        for (uint8_t value = 0x11; value <= 0x20; ++value) {
            key.push_back(value);
        }
        return key;
    }

    /*
     * Get 32 counting bytes from the first value, the record hashes of the golden files.
     */
    [[nodiscard]] static std::vector<uint8_t> getHash(const uint8_t first)
    {
        // one counting sequence of bytes
        std::vector<uint8_t> hash;
        for (uint8_t index = 0; index < 32; ++index) {
            hash.push_back(static_cast<uint8_t>(first + index));
        }
        return hash;
    }

    /*
     * Get the token of the golden files, 48 bytes from 0xA0.
     */
    [[nodiscard]] static std::vector<uint8_t> getToken()
    {
        // one counting sequence of bytes
        std::vector<uint8_t> token;
        for (uint8_t index = 0; index < 48; ++index) {
            token.push_back(static_cast<uint8_t>(0xA0 + index));
        }
        return token;
    }

    /*
     * Get the wall time of the golden files.
     */
    [[nodiscard]] static std::chrono::milliseconds getWallTime()
    {
        // 14 November 2023 22:13:20.123 UTC
        return 1700000000123ms;
    }

    /*
     * Get money of the golden files.
     */
    [[nodiscard]] static Money::Money getMoney(const int64_t amount, const std::string &currencyCode)
    {
        // amount in minor units with its code
        return Money::Money(amount, currencyCode);
    }

    /*
     * Get one line of a statement.
     */
    [[nodiscard]] static AccountBook::StatementLine getLine(
        const uint64_t entryId,
        const LedgerDefinitions::EntryKindType entryKindType,
        const int64_t amount,
        const int64_t balanceAfter,
        const std::chrono::milliseconds wallTime)
    {
        // fill the fields
        AccountBook::StatementLine statementLine;
        statementLine.entryId = entryId;
        statementLine.entryKindType = entryKindType;
        statementLine.amount = getMoney(amount, "EUR");
        statementLine.balanceAfter = getMoney(balanceAfter, "EUR");
        statementLine.wallTime = wallTime;
        return statementLine;
    }

    /*
     * Get the two lines of the golden statement.
     */
    [[nodiscard]] static std::vector<AccountBook::StatementLine> getLines()
    {
        // a deposit and a transfer
        std::vector<AccountBook::StatementLine> statementLines;
        statementLines.push_back(
            getLine(1, LedgerDefinitions::EntryKindType::DEPOSIT, 10000, 10000, 1700000000000ms));
        statementLines.push_back(
            getLine(2, LedgerDefinitions::EntryKindType::TRANSFER, -2500, 7500, getWallTime()));
        return statementLines;
    }

    /*
     * Get one posting.
     */
    [[nodiscard]] static AccountBook::Posting getPosting(const std::string &accountName,
                                                         const int64_t amount)
    {
        // fill the fields
        AccountBook::Posting posting;
        posting.accountName = accountName;
        posting.amount = amount;
        return posting;
    }

    /*
     * Get the entry of a transfer of 25.00 EUR.
     */
    [[nodiscard]] static AccountBook::BookEntry getTransferEntry()
    {
        // one debit and one credit
        AccountBook::BookEntry bookEntry;
        bookEntry.entryKindType = LedgerDefinitions::EntryKindType::TRANSFER;
        bookEntry.accountName = getAliceName();
        bookEntry.currencyCode = "EUR";
        bookEntry.amount = 2500;
        bookEntry.postings.push_back(getPosting(getAliceName(), -2500));
        bookEntry.postings.push_back(getPosting(getBobName(), 2500));
        return bookEntry;
    }

    /*
     * Get the entry of an account that opens with 100.00 EUR.
     */
    [[nodiscard]] static AccountBook::BookEntry getOpenEntry()
    {
        // the money comes from the external account
        AccountBook::BookEntry bookEntry;
        bookEntry.entryKindType = LedgerDefinitions::EntryKindType::OPEN;
        bookEntry.accountName = getAliceName();
        bookEntry.currencyCode = "EUR";
        bookEntry.amount = 10000;
        bookEntry.postings.push_back(getPosting("@external:EUR", -10000));
        bookEntry.postings.push_back(getPosting(getAliceName(), 10000));
        return bookEntry;
    }

    /*
     * Get the entry of a hold, it has a hold key and no postings.
     */
    [[nodiscard]] static AccountBook::BookEntry getHoldEntry()
    {
        // a hold moves no money between accounts
        AccountBook::BookEntry bookEntry;
        bookEntry.entryKindType = LedgerDefinitions::EntryKindType::HOLD;
        bookEntry.accountName = getAliceName();
        bookEntry.currencyCode = "EUR";
        bookEntry.amount = 2500;
        bookEntry.holdKey = getHoldKey();
        return bookEntry;
    }

    /*
     * Get the audit entry of the golden transfer.
     */
    [[nodiscard]] static LedgerMessages::AuditEntry getTransferAuditEntry()
    {
        // entry 42 of the sequence 7 of the first shard
        return LedgerMessages::AuditEntry("shard-0",
                                          7,
                                          42,
                                          getTransferEntry(),
                                          getWallTime(),
                                          std::string(LedgerDefinitions::INSECURE_SCOPE),
                                          getRequestKey(),
                                          "");
    }

    /*
     * Get the audit entry of the golden open entry.
     */
    [[nodiscard]] static LedgerMessages::AuditEntry getOpenAuditEntry()
    {
        // the owner of the new account is named
        return LedgerMessages::AuditEntry("shard-0",
                                          7,
                                          42,
                                          getOpenEntry(),
                                          getWallTime(),
                                          std::string(LedgerDefinitions::INSECURE_SCOPE),
                                          getRequestKey(),
                                          "alice");
    }

    /*
     * Get the status of decoding bytes as the message of a type, UNSUPPORTED_MESSAGE_TYPE for a type without a body.
     * The first type of the range, 0x0100, stands for the audit entry, which only travels inside an audit record.
     */
    [[nodiscard]] static Definitions::MessageStatusType getDecodedStatusType(
        const uint16_t messageType, const std::vector<uint8_t> &body)
    {
        // decode the audit entry, it has no message type of its own
        const uint8_t *data = body.data();
        const size_t size = body.size();
        if (messageType == LedgerDefinitions::FIRST_LEDGER_MESSAGE_TYPE) {
            return LedgerMessages::AuditEntry(data, size).getMessageStatusType();
        }

        // decode the body as the message of the type
        switch (LedgerDefinitions::toLedgerMessageType(messageType)) {
        case LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST: {
            return LedgerMessages::LoginRequest(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::LOGIN_RESPONSE: {
            return LedgerMessages::LoginResponse(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST: {
            return LedgerMessages::OpenAccountRequest(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST: {
            return LedgerMessages::DepositRequest(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST: {
            return LedgerMessages::WithdrawRequest(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST: {
            return LedgerMessages::TransferRequest(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE: {
            return LedgerMessages::EntryResponse(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST: {
            return LedgerMessages::BalanceRequest(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE: {
            return LedgerMessages::BalanceResponse(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST: {
            return LedgerMessages::StatementRequest(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE: {
            return LedgerMessages::StatementResponse(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::HOLD_REQUEST: {
            return LedgerMessages::HoldRequest(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::CREDIT_REQUEST: {
            return LedgerMessages::CreditRequest(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST: {
            return LedgerMessages::SettleRequest(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST: {
            return LedgerMessages::ReverseRequest(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST: {
            return LedgerMessages::AuditRangeRequest(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE: {
            return LedgerMessages::AuditRangeResponse(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::AUDIT_RECORD: {
            return LedgerMessages::AuditRecord(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::AUDIT_HEAD: {
            return LedgerMessages::AuditHead(data, size).getMessageStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::UNKNOWN:
        default: {
            return Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE;
        }
        }
    }

    /*
     * Get the golden files that hold the body of a message with their message types, in catalogue order.
     * The type 0x0100 stands for the audit entry, which has no message type of its own.
     */
    [[nodiscard]] static std::vector<std::pair<std::string, uint16_t>> getGoldenBodies()
    {
        // same list as get_bodies of tools/ledger_reference.py
        return {{"login_request", 0x0101},
                {"login_response", 0x0102},
                {"login_response_refused", 0x0102},
                {"open_account_request", 0x0103},
                {"deposit_request", 0x0105},
                {"deposit_request_extremes", 0x0105},
                {"withdraw_request", 0x0107},
                {"withdraw_request_negative", 0x0107},
                {"transfer_request", 0x0109},
                {"transfer_request_new_writer", 0x0109},
                {"transfer_request_reordered", 0x0109},
                {"entry_response", 0x010A},
                {"entry_response_refused", 0x010A},
                {"entry_response_new_writer", 0x010A},
                {"balance_request", 0x010B},
                {"balance_response", 0x010C},
                {"statement_request", 0x010D},
                {"statement_request_largest", 0x010D},
                {"statement_response", 0x010E},
                {"statement_response_empty", 0x010E},
                {"statement_response_new_writer", 0x010E},
                {"hold_request", 0x010F},
                {"credit_request", 0x0111},
                {"settle_request", 0x0113},
                {"reverse_request", 0x0115},
                {"audit_range_request", 0x0117},
                {"audit_range_request_largest", 0x0117},
                {"audit_range_response", 0x0118},
                {"audit_record", 0x0119},
                {"audit_head", 0x011A},
                {"audit_entry", 0x0100},
                {"audit_entry_open", 0x0100},
                {"audit_entry_hold", 0x0100}};
    }

    /*
     * Get the message type of a seed, the first two bytes big-endian.
     */
    [[nodiscard]] static uint16_t getSeedMessageType(const std::vector<uint8_t> &seed)
    {
        // a seed without its two type bytes has no type
        if (seed.size() < 2) {
            return 0;
        }

        // expose the type
        return static_cast<uint16_t>((seed.at(0) << 8) | seed.at(1));
    }

    /*
     * Get the body of a seed, the bytes behind its message type.
     */
    [[nodiscard]] static std::vector<uint8_t> getSeedBody(const std::vector<uint8_t> &seed)
    {
        // a seed without its two type bytes has no body
        if (seed.size() < 2) {
            return std::vector<uint8_t>();
        }

        // expose the body
        return std::vector<uint8_t>(seed.cbegin() + 2, seed.cend());
    }

    // delete copy and move operators
    TestLedgerMessages(const TestLedgerMessages &other) = delete;
    TestLedgerMessages &operator=(const TestLedgerMessages &other) = delete;
    TestLedgerMessages(TestLedgerMessages &&other) noexcept = delete;
    TestLedgerMessages &operator=(TestLedgerMessages &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestLedgerMessages,
                 "Every ledger message builds the bytes of its golden file",
                 "[LedgerMessages][getBytes]")
{
    // take the keys and the tokens of the golden files
    const std::vector<uint8_t> key = getRequestKey();
    const std::vector<uint8_t> holdKey = getHoldKey();
    const std::vector<uint8_t> token = getToken();
    const std::vector<uint8_t> noToken;

    // check the login messages
    REQUIRE(getHex(LedgerMessages::LoginRequest("alice", "correct horse battery staple").getBytes())
            == getHex(readGoldenFile("login_request")));
    REQUIRE(getHex(LedgerMessages::LoginResponse(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                 token,
                                                 1700000900000ms)
                       .getBytes())
            == getHex(readGoldenFile("login_response")));
    REQUIRE(
        getHex(
            LedgerMessages::LoginResponse(LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS,
                                          noToken,
                                          0ms)
                .getBytes())
        == getHex(readGoldenFile("login_response_refused")));

    // check the requests that post an entry and their answers
    REQUIRE(
        getHex(LedgerMessages::OpenAccountRequest(key, getAliceName(), getMoney(10000, "EUR"), token)
                   .getBytes())
        == getHex(readGoldenFile("open_account_request")));
    REQUIRE(getHex(LedgerMessages::DepositRequest(key, getAliceName(), getMoney(5000, "EUR"), token)
                       .getBytes())
            == getHex(readGoldenFile("deposit_request")));
    REQUIRE(
        getHex(LedgerMessages::DepositRequest(key,
                                              getAliceName(),
                                              getMoney(std::numeric_limits<int64_t>::max(), "KWD"),
                                              token)
                   .getBytes())
        == getHex(readGoldenFile("deposit_request_extremes")));
    REQUIRE(getHex(LedgerMessages::WithdrawRequest(key, getAliceName(), getMoney(1500, "JPY"), token)
                       .getBytes())
            == getHex(readGoldenFile("withdraw_request")));
    REQUIRE(getHex(LedgerMessages::WithdrawRequest(key, getAliceName(), getMoney(-1, "JPY"), noToken)
                       .getBytes())
            == getHex(readGoldenFile("withdraw_request_negative")));
    REQUIRE(getHex(LedgerMessages::TransferRequest(key,
                                                   getAliceName(),
                                                   getBobName(),
                                                   getMoney(2500, "EUR"),
                                                   token)
                       .getBytes())
            == getHex(readGoldenFile("transfer_request")));
    REQUIRE(getHex(LedgerMessages::TransferRequest(key,
                                                   getBobName(),
                                                   getAliceName(),
                                                   getMoney(2500, "EUR"),
                                                   token)
                       .getBytes())
            == getHex(readGoldenFile("transfer_request_reordered")));
    REQUIRE(getHex(LedgerMessages::EntryResponse(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                 42,
                                                 getMoney(7500, "EUR"))
                       .getBytes())
            == getHex(readGoldenFile("entry_response")));
    REQUIRE(
        getHex(LedgerMessages::EntryResponse(LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS,
                                             0,
                                             getMoney(0, "EUR"))
                   .getBytes())
        == getHex(readGoldenFile("entry_response_refused")));

    // check the balance and the statement messages
    REQUIRE(getHex(LedgerMessages::BalanceRequest(getAliceName(), token).getBytes())
            == getHex(readGoldenFile("balance_request")));
    REQUIRE(getHex(LedgerMessages::BalanceResponse(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                   getMoney(7500, "EUR"),
                                                   getMoney(2500, "EUR"))
                       .getBytes())
            == getHex(readGoldenFile("balance_response")));
    REQUIRE(getHex(LedgerMessages::StatementRequest(getAliceName(), 0, 100, token).getBytes())
            == getHex(readGoldenFile("statement_request")));
    REQUIRE(getHex(LedgerMessages::StatementRequest(getAliceName(),
                                                    std::numeric_limits<uint64_t>::max(),
                                                    std::numeric_limits<uint32_t>::max(),
                                                    noToken)
                       .getBytes())
            == getHex(readGoldenFile("statement_request_largest")));
    REQUIRE(getHex(LedgerMessages::StatementResponse(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                     getLines(),
                                                     true)
                       .getBytes())
            == getHex(readGoldenFile("statement_response")));
    REQUIRE(getHex(LedgerMessages::StatementResponse(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                     std::vector<AccountBook::StatementLine>(),
                                                     false)
                       .getBytes())
            == getHex(readGoldenFile("statement_response_empty")));

    // check the requests of the clearing service
    REQUIRE(
        getHex(
            LedgerMessages::HoldRequest(key, holdKey, getAliceName(), getMoney(2500, "EUR"), "alice")
                .getBytes())
        == getHex(readGoldenFile("hold_request")));
    REQUIRE(getHex(LedgerMessages::CreditRequest(key, holdKey, getBobName(), getMoney(2500, "EUR"))
                       .getBytes())
            == getHex(readGoldenFile("credit_request")));
    REQUIRE(getHex(LedgerMessages::SettleRequest(key, holdKey).getBytes())
            == getHex(readGoldenFile("settle_request")));
    REQUIRE(getHex(LedgerMessages::ReverseRequest(key, holdKey).getBytes())
            == getHex(readGoldenFile("reverse_request")));

    // check the audit messages
    REQUIRE(getHex(LedgerMessages::AuditRangeRequest(1, 64).getBytes())
            == getHex(readGoldenFile("audit_range_request")));
    REQUIRE(getHex(LedgerMessages::AuditRangeRequest(static_cast<uint64_t>(0),
                                                     std::numeric_limits<uint64_t>::max())
                       .getBytes())
            == getHex(readGoldenFile("audit_range_request_largest")));
    const LedgerMessages::AuditEntry transferEntry = getTransferAuditEntry();
    const LedgerMessages::AuditEntry openEntry = getOpenAuditEntry();
    REQUIRE(getHex(transferEntry.getBytes()) == getHex(readGoldenFile("audit_entry")));
    REQUIRE(getHex(openEntry.getBytes()) == getHex(readGoldenFile("audit_entry_open")));
    REQUIRE(getHex(LedgerMessages::AuditEntry("shard-0",
                                              7,
                                              42,
                                              getHoldEntry(),
                                              getWallTime(),
                                              std::string(LedgerDefinitions::INSECURE_SCOPE),
                                              key,
                                              "")
                       .getBytes())
            == getHex(readGoldenFile("audit_entry_hold")));
    const LedgerMessages::AuditRecord transferRecord(transferEntry.getBytes(), getHash(0x40));
    const LedgerMessages::AuditRecord openRecord(openEntry.getBytes(), getHash(0x60));
    REQUIRE(getHex(transferRecord.getBytes()) == getHex(readGoldenFile("audit_record")));
    std::vector<LedgerMessages::AuditRecord> auditRecords;
    auditRecords.push_back(openRecord);
    auditRecords.push_back(transferRecord);
    REQUIRE(getHex(LedgerMessages::AuditRangeResponse(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                      auditRecords,
                                                      2)
                       .getBytes())
            == getHex(readGoldenFile("audit_range_response")));
    REQUIRE(getHex(LedgerMessages::AuditHead("shard-0", 2, getHash(0x40)).getBytes())
            == getHex(readGoldenFile("audit_head")));
}

TEST_CASE_METHOD(TestLedgerMessages,
                 "Every golden file decodes and its seed holds the same body",
                 "[LedgerMessages][testGoldenFiles]")
{
    // check that every golden body decodes as the message of its type
    const std::vector<std::pair<std::string, uint16_t>> goldenBodies = getGoldenBodies();
    REQUIRE(goldenBodies.size() == static_cast<size_t>(33));
    std::for_each(goldenBodies.cbegin(),
                  goldenBodies.cend(),
                  [](const std::pair<std::string, uint16_t> &goldenBody) {
                      INFO(goldenBody.first);
                      const std::vector<uint8_t> golden = readGoldenFile(goldenBody.first);
                      REQUIRE_FALSE(golden.empty());
                      REQUIRE(getDecodedStatusType(goldenBody.second, golden)
                              == Definitions::MessageStatusType::DECODED);
                  });

    // check that the seeds of the fuzz target hold the same bodies behind their message type
    std::for_each(goldenBodies.cbegin(),
                  goldenBodies.cend(),
                  [](const std::pair<std::string, uint16_t> &goldenBody) {
                      INFO(goldenBody.first);
                      const std::vector<uint8_t> golden = readGoldenFile(goldenBody.first);
                      const std::vector<uint8_t> seed = readSeedFile(goldenBody.first);
                      REQUIRE(seed.size() == golden.size() + 2);
                      REQUIRE(getSeedMessageType(seed) == goldenBody.second);
                      REQUIRE(getHex(getSeedBody(seed)) == getHex(golden));
                  });
}

TEST_CASE_METHOD(TestLedgerMessages,
                 "Requests decode into the fields they were built from",
                 "[LedgerMessages][testDecodeRequests]")
{
    // check the login request
    const std::vector<uint8_t> loginBody = readGoldenFile("login_request");
    const LedgerMessages::LoginRequest loginRequest(loginBody.data(), loginBody.size());
    REQUIRE(loginRequest.getValid());
    REQUIRE(loginRequest.getUserName() == "alice");
    REQUIRE(loginRequest.getPassword() == "correct horse battery staple");
    REQUIRE(getHex(loginRequest.getBytes()) == getHex(loginBody));

    // check the request that opens an account
    const std::vector<uint8_t> openBody = readGoldenFile("open_account_request");
    const LedgerMessages::OpenAccountRequest openRequest(openBody.data(), openBody.size());
    REQUIRE(openRequest.getValid());
    REQUIRE(openRequest.getRequestKey() == getRequestKey());
    REQUIRE(openRequest.getAccountName() == getAliceName());
    REQUIRE(openRequest.getOpeningAmount().getEqual(getMoney(10000, "EUR")));
    REQUIRE(openRequest.getToken() == getToken());

    // check a deposit of the largest amount in the currency with the most decimal places
    const std::vector<uint8_t> depositBody = readGoldenFile("deposit_request_extremes");
    const LedgerMessages::DepositRequest depositRequest(depositBody.data(), depositBody.size());
    REQUIRE(depositRequest.getValid());
    REQUIRE(depositRequest.getAmount().getAmount() == std::numeric_limits<int64_t>::max());
    REQUIRE(depositRequest.getAmount().getCurrencyCode() == "KWD");

    // check that a withdrawal of a negative amount decodes (the worker answers INVALID_AMOUNT)
    const std::vector<uint8_t> withdrawBody = readGoldenFile("withdraw_request_negative");
    const LedgerMessages::WithdrawRequest withdrawRequest(withdrawBody.data(), withdrawBody.size());
    REQUIRE(withdrawRequest.getValid());
    REQUIRE(withdrawRequest.getAmount().getEqual(getMoney(-1, "JPY")));
    REQUIRE(withdrawRequest.getToken().empty());

    // check the transfer request
    const std::vector<uint8_t> transferBody = readGoldenFile("transfer_request");
    const LedgerMessages::TransferRequest transferRequest(transferBody.data(), transferBody.size());
    REQUIRE(transferRequest.getValid());
    REQUIRE(transferRequest.getRequestKey() == getRequestKey());
    REQUIRE(transferRequest.getFromAccountName() == getAliceName());
    REQUIRE(transferRequest.getToAccountName() == getBobName());
    REQUIRE(transferRequest.getAmount().getEqual(getMoney(2500, "EUR")));
    REQUIRE(transferRequest.getToken() == getToken());
    REQUIRE(getHex(transferRequest.getBytes()) == getHex(transferBody));

    // check the balance request and the statement request
    const std::vector<uint8_t> balanceBody = readGoldenFile("balance_request");
    const LedgerMessages::BalanceRequest balanceRequest(balanceBody.data(), balanceBody.size());
    REQUIRE(balanceRequest.getValid());
    REQUIRE(balanceRequest.getAccountName() == getAliceName());
    const std::vector<uint8_t> statementBody = readGoldenFile("statement_request_largest");
    const LedgerMessages::StatementRequest statementRequest(statementBody.data(),
                                                            statementBody.size());
    REQUIRE(statementRequest.getValid());
    REQUIRE(statementRequest.getAfterEntryId() == std::numeric_limits<uint64_t>::max());
    REQUIRE(statementRequest.getMaximumLineCount() == std::numeric_limits<uint32_t>::max());
    REQUIRE(statementRequest.getToken().empty());

    // check the requests of the clearing service
    const std::vector<uint8_t> holdBody = readGoldenFile("hold_request");
    const LedgerMessages::HoldRequest holdRequest(holdBody.data(), holdBody.size());
    REQUIRE(holdRequest.getValid());
    REQUIRE(holdRequest.getRequestKey() == getRequestKey());
    REQUIRE(holdRequest.getHoldKey() == getHoldKey());
    REQUIRE(holdRequest.getAccountName() == getAliceName());
    REQUIRE(holdRequest.getAmount().getEqual(getMoney(2500, "EUR")));
    REQUIRE(holdRequest.getOwnerName() == "alice");
    const std::vector<uint8_t> creditBody = readGoldenFile("credit_request");
    const LedgerMessages::CreditRequest creditRequest(creditBody.data(), creditBody.size());
    REQUIRE(creditRequest.getValid());
    REQUIRE(creditRequest.getHoldKey() == getHoldKey());
    REQUIRE(creditRequest.getAccountName() == getBobName());
    const std::vector<uint8_t> settleBody = readGoldenFile("settle_request");
    const LedgerMessages::SettleRequest settleRequest(settleBody.data(), settleBody.size());
    REQUIRE(settleRequest.getValid());
    REQUIRE(settleRequest.getRequestKey() == getRequestKey());
    REQUIRE(settleRequest.getHoldKey() == getHoldKey());
    const std::vector<uint8_t> reverseBody = readGoldenFile("reverse_request");
    const LedgerMessages::ReverseRequest reverseRequest(reverseBody.data(), reverseBody.size());
    REQUIRE(reverseRequest.getValid());
    REQUIRE(reverseRequest.getHoldKey() == getHoldKey());

    // check the audit range of the whole 64-bit space
    const std::vector<uint8_t> rangeBody = readGoldenFile("audit_range_request_largest");
    const LedgerMessages::AuditRangeRequest rangeRequest(rangeBody.data(), rangeBody.size());
    REQUIRE(rangeRequest.getValid());
    REQUIRE(rangeRequest.getFirstSequence() == 0ULL);
    REQUIRE(rangeRequest.getLastSequence() == std::numeric_limits<uint64_t>::max());
}

TEST_CASE_METHOD(TestLedgerMessages,
                 "Responses decode into the fields they were built from",
                 "[LedgerMessages][testDecodeResponses]")
{
    // check a login response with a token and a refusal without one
    const std::vector<uint8_t> loginBody = readGoldenFile("login_response");
    const LedgerMessages::LoginResponse loginResponse(loginBody.data(), loginBody.size());
    REQUIRE(loginResponse.getValid());
    REQUIRE(loginResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(loginResponse.getToken() == getToken());
    REQUIRE(loginResponse.getExpiryTime() == 1700000900000ms);
    const std::vector<uint8_t> refusedBody = readGoldenFile("login_response_refused");
    const LedgerMessages::LoginResponse refusedLogin(refusedBody.data(), refusedBody.size());
    REQUIRE(refusedLogin.getValid());
    REQUIRE(refusedLogin.getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    REQUIRE(refusedLogin.getToken().empty());
    REQUIRE(refusedLogin.getExpiryTime() == 0ms);

    // check an entry response and a refusal with entry id 0 and zero money of the request
    const std::vector<uint8_t> entryBody = readGoldenFile("entry_response");
    const LedgerMessages::EntryResponse entryResponse(entryBody.data(), entryBody.size());
    REQUIRE(entryResponse.getValid());
    REQUIRE(entryResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(entryResponse.getEntryId() == 42ULL);
    REQUIRE(entryResponse.getBalance().getEqual(getMoney(7500, "EUR")));
    const std::vector<uint8_t> refusalBody = readGoldenFile("entry_response_refused");
    const LedgerMessages::EntryResponse refusal(refusalBody.data(), refusalBody.size());
    REQUIRE(refusal.getValid());
    REQUIRE(refusal.getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);
    REQUIRE(refusal.getEntryId() == 0ULL);
    REQUIRE(refusal.getBalance().getEqual(getMoney(0, "EUR")));

    // check the balance response
    const std::vector<uint8_t> balanceBody = readGoldenFile("balance_response");
    const LedgerMessages::BalanceResponse balanceResponse(balanceBody.data(), balanceBody.size());
    REQUIRE(balanceResponse.getValid());
    REQUIRE(balanceResponse.getBalance().getEqual(getMoney(7500, "EUR")));
    REQUIRE(balanceResponse.getHeldAmount().getEqual(getMoney(2500, "EUR")));

    // check the statement response with its two lines
    const std::vector<uint8_t> statementBody = readGoldenFile("statement_response");
    const LedgerMessages::StatementResponse statementResponse(statementBody.data(),
                                                              statementBody.size());
    REQUIRE(statementResponse.getValid());
    REQUIRE(statementResponse.getMore());
    const std::vector<AccountBook::StatementLine> &statementLines = statementResponse
                                                                        .getStatementLines();
    REQUIRE(statementLines.size() == static_cast<size_t>(2));
    REQUIRE(statementLines.at(0).entryId == 1ULL);
    REQUIRE(statementLines.at(0).entryKindType == LedgerDefinitions::EntryKindType::DEPOSIT);
    REQUIRE(statementLines.at(0).amount.getEqual(getMoney(10000, "EUR")));
    REQUIRE(statementLines.at(0).balanceAfter.getEqual(getMoney(10000, "EUR")));
    REQUIRE(statementLines.at(0).wallTime == 1700000000000ms);
    REQUIRE(statementLines.at(1).entryId == 2ULL);
    REQUIRE(statementLines.at(1).entryKindType == LedgerDefinitions::EntryKindType::TRANSFER);
    REQUIRE(statementLines.at(1).amount.getEqual(getMoney(-2500, "EUR")));
    REQUIRE(statementLines.at(1).balanceAfter.getEqual(getMoney(7500, "EUR")));
    REQUIRE(statementLines.at(1).wallTime == getWallTime());
    const std::vector<uint8_t> emptyBody = readGoldenFile("statement_response_empty");
    const LedgerMessages::StatementResponse emptyResponse(emptyBody.data(), emptyBody.size());
    REQUIRE(emptyResponse.getValid());
    REQUIRE(emptyResponse.getStatementLines().empty());
    REQUIRE_FALSE(emptyResponse.getMore());

    // check the audit head and the audit range response
    const std::vector<uint8_t> headBody = readGoldenFile("audit_head");
    const LedgerMessages::AuditHead auditHead(headBody.data(), headBody.size());
    REQUIRE(auditHead.getValid());
    REQUIRE(auditHead.getShardName() == "shard-0");
    REQUIRE(auditHead.getHeadSequence() == 2ULL);
    REQUIRE(auditHead.getHeadHash() == getHash(0x40));
    const std::vector<uint8_t> rangeBody = readGoldenFile("audit_range_response");
    const LedgerMessages::AuditRangeResponse rangeResponse(rangeBody.data(), rangeBody.size());
    REQUIRE(rangeResponse.getValid());
    REQUIRE(rangeResponse.getHeadSequence() == 2ULL);
    REQUIRE(rangeResponse.getAuditRecords().size() == static_cast<size_t>(2));
    REQUIRE(getHex(rangeResponse.getAuditRecords().at(0).getEntryBytes())
            == getHex(readGoldenFile("audit_entry_open")));
    REQUIRE(rangeResponse.getAuditRecords().at(0).getRecordHash() == getHash(0x60));
    REQUIRE(getHex(rangeResponse.getAuditRecords().at(1).getEntryBytes())
            == getHex(readGoldenFile("audit_entry")));
    REQUIRE(rangeResponse.getAuditRecords().at(1).getRecordHash() == getHash(0x40));
}

TEST_CASE_METHOD(TestLedgerMessages,
                 "An audit entry keeps its postings, hold key and owner",
                 "[LedgerMessages][testAuditEntry]")
{
    // check a transfer entry with two postings
    const std::vector<uint8_t> transferBody = readGoldenFile("audit_entry");
    const LedgerMessages::AuditEntry transferEntry(transferBody.data(), transferBody.size());
    REQUIRE(transferEntry.getValid());
    REQUIRE(transferEntry.getShardName() == "shard-0");
    REQUIRE(transferEntry.getSequence() == 7ULL);
    REQUIRE(transferEntry.getEntryId() == 42ULL);
    REQUIRE(transferEntry.getWallTime() == getWallTime());
    REQUIRE(transferEntry.getScope() == "insecure");
    REQUIRE(transferEntry.getRequestKey() == getRequestKey());
    REQUIRE(transferEntry.getOwnerName().empty());
    const AccountBook::BookEntry &bookEntry = transferEntry.getBookEntry();
    REQUIRE(bookEntry.entryKindType == LedgerDefinitions::EntryKindType::TRANSFER);
    REQUIRE(bookEntry.accountName == getAliceName());
    REQUIRE(bookEntry.currencyCode == "EUR");
    REQUIRE(bookEntry.amount == static_cast<int64_t>(2500));
    REQUIRE(bookEntry.holdKey.empty());
    REQUIRE(bookEntry.postings.size() == static_cast<size_t>(2));
    REQUIRE(bookEntry.postings.at(0).accountName == getAliceName());
    REQUIRE(bookEntry.postings.at(0).amount == static_cast<int64_t>(-2500));
    REQUIRE(bookEntry.postings.at(1).accountName == getBobName());
    REQUIRE(bookEntry.postings.at(1).amount == static_cast<int64_t>(2500));

    // check that an open entry names its owner
    const std::vector<uint8_t> openBody = readGoldenFile("audit_entry_open");
    const LedgerMessages::AuditEntry openEntry(openBody.data(), openBody.size());
    REQUIRE(openEntry.getValid());
    REQUIRE(openEntry.getOwnerName() == "alice");
    REQUIRE(openEntry.getBookEntry().postings.at(0).accountName == "@external:EUR");

    // check that a hold entry has a hold key and no postings
    const std::vector<uint8_t> holdBody = readGoldenFile("audit_entry_hold");
    const LedgerMessages::AuditEntry holdEntry(holdBody.data(), holdBody.size());
    REQUIRE(holdEntry.getValid());
    REQUIRE(holdEntry.getBookEntry().entryKindType == LedgerDefinitions::EntryKindType::HOLD);
    REQUIRE(holdEntry.getBookEntry().holdKey == getHoldKey());
    REQUIRE(holdEntry.getBookEntry().postings.empty());

    // check that an audit record carries the entry bytes unchanged
    const std::vector<uint8_t> recordBody = readGoldenFile("audit_record");
    const LedgerMessages::AuditRecord auditRecord(recordBody.data(), recordBody.size());
    REQUIRE(auditRecord.getValid());
    REQUIRE(auditRecord.getEntryBytes() == transferBody);
    REQUIRE(auditRecord.getRecordHash() == getHash(0x40));

    // check that the received entry bytes decode to the same entry
    const LedgerMessages::AuditEntry rebuiltEntry(auditRecord.getEntryBytes().data(),
                                                  auditRecord.getEntryBytes().size());
    REQUIRE(rebuiltEntry.getValid());
    REQUIRE(getHex(rebuiltEntry.getBytes()) == getHex(transferBody));
}

TEST_CASE_METHOD(
    TestLedgerMessages,
    "A reader of version 1 accepts the fields that a newer writer appended and keeps their bytes",
    "[LedgerMessages][testAppendedFields]")
{
    // check a transfer request of a newer writer with two more fields behind the token
    const std::vector<uint8_t> newBody = readGoldenFile("transfer_request_new_writer");
    const std::vector<uint8_t> oldBody = readGoldenFile("transfer_request");
    REQUIRE(newBody.size() > oldBody.size());
    const LedgerMessages::TransferRequest newRequest(newBody.data(), newBody.size());
    const LedgerMessages::TransferRequest oldRequest(oldBody.data(), oldBody.size());
    REQUIRE(newRequest.getValid());
    REQUIRE(newRequest.getFromAccountName() == oldRequest.getFromAccountName());
    REQUIRE(newRequest.getToAccountName() == oldRequest.getToAccountName());
    REQUIRE(newRequest.getAmount().getEqual(oldRequest.getAmount()));
    REQUIRE(newRequest.getToken() == oldRequest.getToken());

    // check that the received bytes stay and the content is the one of the old writer
    REQUIRE(getHex(newRequest.getBytes()) == getHex(newBody));
    REQUIRE(newRequest.getContentBytes() == oldRequest.getContentBytes());

    // check a response with a fee behind the balance
    const std::vector<uint8_t> entryBody = readGoldenFile("entry_response_new_writer");
    const LedgerMessages::EntryResponse entryResponse(entryBody.data(), entryBody.size());
    REQUIRE(entryResponse.getValid());
    REQUIRE(entryResponse.getEntryId() == 42ULL);
    REQUIRE(entryResponse.getBalance().getEqual(getMoney(7500, "EUR")));
    REQUIRE(getHex(entryResponse.getBytes()) == getHex(entryBody));

    // check statement lines with a sixth field in a response with a fourth one
    const std::vector<uint8_t> statementBody = readGoldenFile("statement_response_new_writer");
    const LedgerMessages::StatementResponse statementResponse(statementBody.data(),
                                                              statementBody.size());
    REQUIRE(statementResponse.getValid());
    REQUIRE(statementResponse.getStatementLines().size() == static_cast<size_t>(2));
    REQUIRE(
        statementResponse.getStatementLines().at(1).balanceAfter.getEqual(getMoney(7500, "EUR")));
    REQUIRE_FALSE(statementResponse.getMore());
    REQUIRE(getHex(statementResponse.getBytes()) == getHex(statementBody));

    // check that a message built from a received one has the bytes of the old layout again
    const LedgerMessages::TransferRequest rebuilt(newRequest.getRequestKey(),
                                                  newRequest.getFromAccountName(),
                                                  newRequest.getToAccountName(),
                                                  newRequest.getAmount(),
                                                  newRequest.getToken());
    REQUIRE(getHex(rebuilt.getBytes()) == getHex(oldBody));
}

TEST_CASE_METHOD(
    TestLedgerMessages,
    "The content bytes leave out the token, so a refreshed token keeps the fingerprint",
    "[LedgerMessages][getContentBytes]")
{
    // build a transfer with the golden token, with another token and without one
    const std::vector<uint8_t> key = getRequestKey();
    const std::vector<uint8_t> otherToken(LedgerSettings::MAXIMUM_TOKEN_SIZE, 0x5A);
    const LedgerMessages::TransferRequest transfer(key,
                                                   getAliceName(),
                                                   getBobName(),
                                                   getMoney(2500, "EUR"),
                                                   getToken());
    const LedgerMessages::TransferRequest refreshed(key,
                                                    getAliceName(),
                                                    getBobName(),
                                                    getMoney(2500, "EUR"),
                                                    otherToken);
    const LedgerMessages::TransferRequest withoutToken(key,
                                                       getAliceName(),
                                                       getBobName(),
                                                       getMoney(2500, "EUR"),
                                                       std::vector<uint8_t>());

    // check that the content of every transfer is the same and the bytes are not
    REQUIRE(transfer.getContentBytes() == refreshed.getContentBytes());
    REQUIRE(transfer.getContentBytes() == withoutToken.getContentBytes());
    REQUIRE_FALSE(getHex(transfer.getBytes()) == getHex(refreshed.getBytes()));

    // check the array of 4 fields instead of 5 with the bytes before the token
    const std::vector<uint8_t> content = transfer.getContentBytes();
    const std::vector<uint8_t> &bytes = transfer.getBytes();
    const size_t tokenFieldSize = 2 + getToken().size();
    REQUIRE(content.size() == bytes.size() - tokenFieldSize);
    REQUIRE(content.at(0) == 0x94);
    REQUIRE(bytes.at(0) == 0x95);
    REQUIRE(std::vector<uint8_t>(content.cbegin() + 1, content.cend())
            == std::vector<uint8_t>(bytes.cbegin() + 1,
                                    bytes.cend() - static_cast<std::ptrdiff_t>(tokenFieldSize)));

    // check that every field of the content changes it
    const std::vector<LedgerMessages::TransferRequest> changed
        = {LedgerMessages::TransferRequest(getHoldKey(),
                                           getAliceName(),
                                           getBobName(),
                                           getMoney(2500, "EUR"),
                                           getToken()),
           LedgerMessages::TransferRequest(key,
                                           getAliceName() + "x",
                                           getBobName(),
                                           getMoney(2500, "EUR"),
                                           getToken()),
           LedgerMessages::TransferRequest(key,
                                           getAliceName(),
                                           getBobName() + "x",
                                           getMoney(2500, "EUR"),
                                           getToken()),
           LedgerMessages::TransferRequest(key,
                                           getAliceName(),
                                           getBobName(),
                                           getMoney(2501, "EUR"),
                                           getToken()),
           LedgerMessages::TransferRequest(key,
                                           getAliceName(),
                                           getBobName(),
                                           getMoney(2500, "USD"),
                                           getToken())};
    std::for_each(changed.cbegin(),
                  changed.cend(),
                  [&transfer](const LedgerMessages::TransferRequest &changedTransfer) {
                      REQUIRE(changedTransfer.getValid());
                      REQUIRE_FALSE(changedTransfer.getContentBytes() == transfer.getContentBytes());
                  });

    // check the other requests with a token
    const LedgerMessages::OpenAccountRequest open(key,
                                                  getAliceName(),
                                                  getMoney(10000, "EUR"),
                                                  getToken());
    const LedgerMessages::OpenAccountRequest openRefreshed(key,
                                                           getAliceName(),
                                                           getMoney(10000, "EUR"),
                                                           otherToken);
    REQUIRE(open.getContentBytes() == openRefreshed.getContentBytes());
    REQUIRE_FALSE(open.getContentBytes().empty());
    REQUIRE(open.getContentBytes().at(0) == 0x93);
    const LedgerMessages::DepositRequest deposit(key,
                                                 getAliceName(),
                                                 getMoney(5000, "EUR"),
                                                 getToken());
    const LedgerMessages::DepositRequest depositRefreshed(key,
                                                          getAliceName(),
                                                          getMoney(5000, "EUR"),
                                                          otherToken);
    REQUIRE(deposit.getContentBytes() == depositRefreshed.getContentBytes());
    const LedgerMessages::WithdrawRequest withdraw(key,
                                                   getAliceName(),
                                                   getMoney(5000, "EUR"),
                                                   getToken());
    const LedgerMessages::WithdrawRequest withdrawRefreshed(key,
                                                            getAliceName(),
                                                            getMoney(5000, "EUR"),
                                                            otherToken);
    REQUIRE(withdraw.getContentBytes() == withdrawRefreshed.getContentBytes());

    // check that a deposit and a withdrawal share the content (their message types tell them apart)
    REQUIRE(deposit.getContentBytes() == withdraw.getContentBytes());

    // check that the content of a received message equals the content of the built one
    const std::vector<uint8_t> body = readGoldenFile("transfer_request");
    const LedgerMessages::TransferRequest received(body.data(), body.size());
    REQUIRE(received.getContentBytes() == transfer.getContentBytes());
}

TEST_CASE_METHOD(TestLedgerMessages,
                 "A reordered array moves the money to the wrong account without an error (L061)",
                 "[LedgerMessages][testReorderedFields]")
{
    // check two strings that swap places (they have the same type, so the reader can not tell)
    const std::vector<uint8_t> originalBody = readGoldenFile("transfer_request");
    const std::vector<uint8_t> reorderedBody = readGoldenFile("transfer_request_reordered");
    REQUIRE_FALSE(originalBody == reorderedBody);
    REQUIRE(originalBody.size() == reorderedBody.size());
    const LedgerMessages::TransferRequest original(originalBody.data(), originalBody.size());
    const LedgerMessages::TransferRequest reordered(reorderedBody.data(), reorderedBody.size());
    REQUIRE(original.getValid());
    REQUIRE(reordered.getValid());
    REQUIRE(reordered.getFromAccountName() == original.getToAccountName());
    REQUIRE(reordered.getToAccountName() == original.getFromAccountName());
    REQUIRE(reordered.getAmount().getEqual(original.getAmount()));

    // check that the content differs, so idempotency does not treat them as the same request
    REQUIRE_FALSE(reordered.getContentBytes() == original.getContentBytes());

    // check that a field of another type which moves is refused, the money in the place of a name
    const std::vector<uint8_t> movedSeed = readSeedFile("transfer_request_moved_amount");
    REQUIRE(movedSeed.size() > static_cast<size_t>(2));
    const std::vector<uint8_t> moved = getSeedBody(movedSeed);
    const LedgerMessages::TransferRequest movedRequest(moved.data(), moved.size());
    REQUIRE_FALSE(movedRequest.getValid());
    REQUIRE(movedRequest.getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(movedRequest.getFromAccountName().empty());
}

TEST_CASE_METHOD(
    TestLedgerMessages,
    "The transfer request of the golden envelope reaches the decoder through the envelope",
    "[LedgerMessages][testEnvelope]")
{
    // check that the envelope of version 1 carries the body as bin
    const std::vector<uint8_t> envelopeBytes = readGoldenFile("transfer_request_envelope");
    REQUIRE_FALSE(envelopeBytes.empty());
    const Envelope::Envelope envelope(envelopeBytes.data(), envelopeBytes.size());
    REQUIRE(envelope.getValid());
    REQUIRE(envelope.getVersion() == static_cast<uint8_t>(1));
    REQUIRE(envelope.getMessageType()
            == LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST));
    REQUIRE(envelope.getRequestId() == 7ULL);
    REQUIRE(envelope.getSentTime() == getWallTime());
    REQUIRE(getHex(envelope.getBody()) == getHex(readGoldenFile("transfer_request")));

    // check that a built envelope has the bytes of the golden one
    const LedgerMessages::TransferRequest transfer(getRequestKey(),
                                                   getAliceName(),
                                                   getBobName(),
                                                   getMoney(2500, "EUR"),
                                                   getToken());
    const Envelope::Envelope built(LedgerDefinitions::fromLedgerMessageType(
                                       LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST),
                                   7,
                                   getWallTime(),
                                   transfer.getBytes());
    REQUIRE(getHex(built.getBytes()) == getHex(envelopeBytes));
}

TEST_CASE_METHOD(
    TestLedgerMessages,
    "The decoder refuses every field that breaks a rule of section 10 with MALFORMED_PAYLOAD",
    "[LedgerMessages][testMalformedPayload]")
{
    // check the seeds of tools/ledger_reference.py that break one rule each, a field or the bytes
    const std::map<std::string, Definitions::MessageStatusType> refusals
        = {{"transfer_request_float_amount", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_float32_amount", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_integer_amount", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_wrong_extension", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_short_money", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_long_money", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_unknown_currency", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_lowercase_currency",
            Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_short_key", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_long_key", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_key_as_string", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_name_as_integer", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_invalid_utf8", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_huge_token", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_missing_token", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_empty_array", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_not_an_array", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_moved_amount", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"login_request_long_name", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"login_response_status_zero", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"login_response_status_unknown", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"login_response_status_wide", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"login_response_status_float", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"entry_response_negative_id", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"statement_request_wide_count", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"statement_response_unknown_kind", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"statement_response_short_line", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"statement_response_not_bool", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"audit_record_short_hash", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"audit_head_long_hash", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"audit_range_request_negative", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"audit_entry_currency_mismatch", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"audit_entry_short_hold_key", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"audit_entry_bad_posting", Definitions::MessageStatusType::MALFORMED_PAYLOAD},
           {"transfer_request_trailing_byte", Definitions::MessageStatusType::TRAILING_BYTES},
           {"transfer_request_truncated", Definitions::MessageStatusType::TRUNCATED},
           {"transfer_request_array_bomb", Definitions::MessageStatusType::LIMIT_EXCEEDED},
           {"statement_response_line_bomb", Definitions::MessageStatusType::LIMIT_EXCEEDED}};
    REQUIRE(refusals.size() == static_cast<size_t>(38));
    std::for_each(refusals.cbegin(),
                  refusals.cend(),
                  [](const std::pair<const std::string, Definitions::MessageStatusType> &refusal) {
                      INFO(refusal.first);
                      const std::vector<uint8_t> seed = readSeedFile(refusal.first);
                      REQUIRE(seed.size() > static_cast<size_t>(2));
                      REQUIRE(getDecodedStatusType(getSeedMessageType(seed), getSeedBody(seed))
                              == refusal.second);
                  });

    // check a reserved type, it has no body to decode
    const std::vector<uint8_t> reserved = readSeedFile("reserved_type_0104");
    REQUIRE(getSeedMessageType(reserved) == 0x0104);
    REQUIRE(getDecodedStatusType(0x0104, getSeedBody(reserved))
            == Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
}

TEST_CASE_METHOD(TestLedgerMessages,
                 "A refused message keeps no field and no byte",
                 "[LedgerMessages][testRefusedFields]")
{
    // check a transfer with a float for the amount
    const std::vector<uint8_t> body = getSeedBody(readSeedFile("transfer_request_float_amount"));
    const LedgerMessages::TransferRequest transfer(body.data(), body.size());
    REQUIRE_FALSE(transfer.getValid());
    REQUIRE(transfer.getBytes().empty());
    REQUIRE(transfer.getRequestKey().empty());
    REQUIRE(transfer.getFromAccountName().empty());
    REQUIRE(transfer.getToAccountName().empty());
    REQUIRE(transfer.getToken().empty());
    REQUIRE_FALSE(transfer.getAmount().getValid());

    // check a status that the protocol does not know
    const std::vector<uint8_t> statusBody = getSeedBody(
        readSeedFile("login_response_status_unknown"));
    const LedgerMessages::LoginResponse loginResponse(statusBody.data(), statusBody.size());
    REQUIRE_FALSE(loginResponse.getValid());
    REQUIRE(loginResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::UNKNOWN);
    REQUIRE(loginResponse.getBytes().empty());
}

TEST_CASE_METHOD(TestLedgerMessages,
                 "Every cut of a golden message is refused and one more byte is TRAILING_BYTES",
                 "[LedgerMessages][testCutMessages]")
{
    // check every golden message cut at every size and with one byte more
    const std::vector<std::pair<std::string, uint16_t>> goldenBodies = getGoldenBodies();
    std::for_each(goldenBodies.cbegin(),
                  goldenBodies.cend(),
                  [](const std::pair<std::string, uint16_t> &goldenBody) {
                      // a message cut anywhere is never valid
                      INFO(goldenBody.first);
                      const std::vector<uint8_t> golden = readGoldenFile(goldenBody.first);
                      bool allRefused = true;
                      for (size_t size = 0; size < golden.size(); ++size) {
                          const std::vector<uint8_t> cut(golden.cbegin(),
                                                         golden.cbegin()
                                                             + static_cast<std::ptrdiff_t>(size));
                          allRefused = getDecodedStatusType(goldenBody.second, cut)
                                           != Definitions::MessageStatusType::DECODED
                                       && allRefused;
                      }
                      REQUIRE(allRefused);

                      // a byte behind the message is a trailing byte
                      std::vector<uint8_t> longer(golden);
                      longer.push_back(0x00);
                      REQUIRE(getDecodedStatusType(goldenBody.second, longer)
                              == Definitions::MessageStatusType::TRAILING_BYTES);
                  });

    // check no bytes at all, with and without a pointer
    REQUIRE(LedgerMessages::TransferRequest(nullptr, 0).getMessageStatusType()
            != Definitions::MessageStatusType::DECODED);
    REQUIRE_FALSE(LedgerMessages::LoginRequest(nullptr, 0).getValid());
    REQUIRE_FALSE(LedgerMessages::AuditHead(nullptr, 0).getValid());
}

TEST_CASE_METHOD(TestLedgerMessages,
                 "The builders refuse money of an unknown currency and fields above the limits",
                 "[LedgerMessages][testBuilderLimits]")
{
    // check money outside the currency table, it has no extension and the message is not built
    const LedgerMessages::DepositRequest unknownCurrency(getRequestKey(),
                                                         getAliceName(),
                                                         getMoney(100, "XYZ"),
                                                         getToken());
    REQUIRE_FALSE(unknownCurrency.getValid());
    REQUIRE(unknownCurrency.getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(unknownCurrency.getBytes().empty());
    REQUIRE(unknownCurrency.getAccountName().empty());
    REQUIRE(unknownCurrency.getContentBytes().empty());
    const LedgerMessages::EntryResponse
        defaultMoney(LedgerDefinitions::LedgerStatusType::UNKNOWN_CURRENCY, 0, Money::Money());
    REQUIRE_FALSE(defaultMoney.getValid());

    // check that one wrong line makes the statement fail as a whole
    std::vector<AccountBook::StatementLine> lines = getLines();
    lines.at(1).balanceAfter = getMoney(1, "XYZ");
    const LedgerMessages::StatementResponse badLine(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                    lines,
                                                    false);
    REQUIRE_FALSE(badLine.getValid());
    REQUIRE(badLine.getStatementLines().empty());

    // check a binary above the limit of the build, it does not fit the writer
    const std::vector<uint8_t> hugeToken(Settings::MaximumBinarySize + 1, 0x11);
    const LedgerMessages::BalanceRequest hugeRequest(getAliceName(), hugeToken);
    REQUIRE_FALSE(hugeRequest.getValid());
    REQUIRE(hugeRequest.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(hugeRequest.getToken().empty());

    // check a string above the limit of the build
    const std::string hugeName(Settings::MaximumStringSize + 1, 'a');
    const LedgerMessages::BalanceRequest hugeNameRequest(hugeName, getToken());
    REQUIRE_FALSE(hugeNameRequest.getValid());
    REQUIRE(hugeNameRequest.getMessageStatusType()
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
}

TEST_CASE_METHOD(
    TestLedgerMessages,
    "The sizes that the decoder checks are the sizes of the protocol, on both sides of each limit",
    "[LedgerMessages][testFieldSizes]")
{
    // check a token of the largest size and one byte more (the decoder refuses it, not the builder)
    const std::vector<uint8_t> largestToken(LedgerSettings::MAXIMUM_TOKEN_SIZE, 0x22);
    const LedgerMessages::BalanceRequest largest(getAliceName(), largestToken);
    REQUIRE(largest.getValid());
    REQUIRE(LedgerMessages::BalanceRequest(largest.getBytes().data(), largest.getBytes().size())
                .getValid());
    const std::vector<uint8_t> tooLargeToken(LedgerSettings::MAXIMUM_TOKEN_SIZE + 1, 0x22);
    const LedgerMessages::BalanceRequest tooLarge(getAliceName(), tooLargeToken);
    REQUIRE(tooLarge.getValid());
    const LedgerMessages::BalanceRequest tooLargeDecoded(tooLarge.getBytes().data(),
                                                         tooLarge.getBytes().size());
    REQUIRE(tooLargeDecoded.getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // check a user name and a password of their largest sizes and one character more
    const std::string longestName(LedgerSettings::MAXIMUM_USER_NAME_LENGTH, 'u');
    const std::string longestPassword(LedgerSettings::MAXIMUM_PASSWORD_LENGTH, 'p');
    const LedgerMessages::LoginRequest longestLogin(longestName, longestPassword);
    REQUIRE(longestLogin.getValid());
    REQUIRE(
        LedgerMessages::LoginRequest(longestLogin.getBytes().data(), longestLogin.getBytes().size())
            .getValid());
    const LedgerMessages::LoginRequest longName(longestName + "u", "password");
    REQUIRE(longName.getValid());
    REQUIRE_FALSE(
        LedgerMessages::LoginRequest(longName.getBytes().data(), longName.getBytes().size())
            .getValid());
    if (Settings::MaximumStringSize > LedgerSettings::MAXIMUM_PASSWORD_LENGTH) {
        const LedgerMessages::LoginRequest longPassword("alice", longestPassword + "p");
        REQUIRE(longPassword.getValid());
        REQUIRE_FALSE(LedgerMessages::LoginRequest(longPassword.getBytes().data(),
                                                   longPassword.getBytes().size())
                          .getValid());
    }

    // check keys of 15 and 17 bytes (a lenient writer builds them, the decoder refuses them)
    const std::vector<uint8_t> key = getRequestKey();
    const std::vector<uint8_t> shortKey(key.cbegin(), key.cbegin() + 15);
    std::vector<uint8_t> longKey(key);
    longKey.push_back(0x11);
    const LedgerMessages::SettleRequest shortSettle(shortKey, getHoldKey());
    const LedgerMessages::SettleRequest longSettle(key, longKey);
    REQUIRE(shortSettle.getValid());
    REQUIRE(longSettle.getValid());
    REQUIRE_FALSE(
        LedgerMessages::SettleRequest(shortSettle.getBytes().data(), shortSettle.getBytes().size())
            .getValid());
    REQUIRE_FALSE(
        LedgerMessages::SettleRequest(longSettle.getBytes().data(), longSettle.getBytes().size())
            .getValid());

    // check hashes of 31 and 33 bytes
    const std::vector<uint8_t> fullHash = getHash(0x40);
    const std::vector<uint8_t> shortHash(fullHash.cbegin(), fullHash.cbegin() + 31);
    std::vector<uint8_t> longHash(getHash(0x40));
    longHash.push_back(0x00);
    const LedgerMessages::AuditHead shortHead("shard-0", 1, shortHash);
    const LedgerMessages::AuditHead longHead("shard-0", 1, longHash);
    REQUIRE(shortHead.getValid());
    REQUIRE(longHead.getValid());
    REQUIRE_FALSE(LedgerMessages::AuditHead(shortHead.getBytes().data(), shortHead.getBytes().size())
                      .getValid());
    REQUIRE_FALSE(LedgerMessages::AuditHead(longHead.getBytes().data(), longHead.getBytes().size())
                      .getValid());
    const LedgerMessages::AuditRecord shortRecord(getTransferAuditEntry().getBytes(), shortHash);
    REQUIRE_FALSE(
        LedgerMessages::AuditRecord(shortRecord.getBytes().data(), shortRecord.getBytes().size())
            .getValid());
}

TEST_CASE_METHOD(
    TestLedgerMessages,
    "The account name rule belongs to the worker, so the decoder accepts every string as a name",
    "[LedgerMessages][testAccountNames]")
{
    // check names that break the naming rule (the worker answers INVALID_ACCOUNT_NAME)
    const std::string longName(LedgerSettings::MAXIMUM_ACCOUNT_NAME_LENGTH + 1, 'a');
    const std::vector<std::string> names
        = {"Bad-Name", "UPPER", "@external:EUR", "", "with space", longName};
    std::for_each(names.cbegin(), names.cend(), [](const std::string &name) {
        INFO(name);
        const LedgerMessages::DepositRequest built(getRequestKey(),
                                                   name,
                                                   getMoney(100, "EUR"),
                                                   std::vector<uint8_t>());
        REQUIRE(built.getValid());
        const LedgerMessages::DepositRequest received(built.getBytes().data(),
                                                      built.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(received.getAccountName() == name);
    });

    // check a transfer of an account to itself (the worker answers SAME_ACCOUNT)
    const LedgerMessages::TransferRequest same(getRequestKey(),
                                               getAliceName(),
                                               getAliceName(),
                                               getMoney(100, "EUR"),
                                               std::vector<uint8_t>());
    REQUIRE(
        LedgerMessages::TransferRequest(same.getBytes().data(), same.getBytes().size()).getValid());

    // check an amount of zero (the worker answers INVALID_AMOUNT)
    const LedgerMessages::DepositRequest zero(getRequestKey(),
                                              getAliceName(),
                                              getMoney(0, "EUR"),
                                              std::vector<uint8_t>());
    REQUIRE(
        LedgerMessages::DepositRequest(zero.getBytes().data(), zero.getBytes().size()).getValid());
}

TEST_CASE_METHOD(
    TestLedgerMessages,
    "Every ledger status that is on the list decodes in a response, the others are refused",
    "[LedgerMessages][testLedgerStatus]")
{
    // check the statuses 1 to 24 (only a client reports 24, a reader still understands it)
    for (uint8_t value = 1; value <= 24; ++value) {
        const LedgerMessages::EntryResponse built(LedgerDefinitions::toLedgerStatusType(value),
                                                  0,
                                                  getMoney(0, "EUR"));
        REQUIRE(built.getValid());
        const LedgerMessages::EntryResponse received(built.getBytes().data(),
                                                     built.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(LedgerDefinitions::fromLedgerStatusType(received.getLedgerStatusType()) == value);
    }

    // check the unknown status, it is written as 0 and refused by the reader
    const LedgerMessages::EntryResponse unknown(LedgerDefinitions::LedgerStatusType::UNKNOWN,
                                                0,
                                                getMoney(0, "EUR"));
    REQUIRE(unknown.getValid());
    REQUIRE_FALSE(LedgerMessages::EntryResponse(unknown.getBytes().data(), unknown.getBytes().size())
                      .getValid());
}

TEST_CASE_METHOD(TestLedgerMessages,
                 "A full statement page of 16 lines fits the limits of every build",
                 "[LedgerMessages][testStatementPage]")
{
    // build 16 lines, the array limit of the small build and the largest page that it decodes
    std::vector<AccountBook::StatementLine> lines;
    for (uint64_t entryId = 1; entryId <= 16; ++entryId) {
        lines.push_back(getLine(entryId,
                                LedgerDefinitions::EntryKindType::DEPOSIT,
                                100,
                                static_cast<int64_t>(entryId) * 100,
                                getWallTime()));
    }
    const LedgerMessages::StatementResponse built(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                  lines,
                                                  true);
    REQUIRE(built.getValid());
    REQUIRE(built.getBytes().size() <= Settings::MaximumBinarySize);

    // check that the page decodes to the same lines and builds the same bytes
    const LedgerMessages::StatementResponse received(built.getBytes().data(),
                                                     built.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getMore());
    REQUIRE(received.getStatementLines().size() == static_cast<size_t>(16));
    REQUIRE(received.getStatementLines().at(15).entryId == 16ULL);
    REQUIRE(received.getStatementLines().at(15).balanceAfter.getEqual(getMoney(1600, "EUR")));
    REQUIRE(getHex(received.getBytes()) == getHex(built.getBytes()));

    // check 17 lines (the small build refuses them while writing, the default build reads them)
    lines.push_back(
        getLine(17, LedgerDefinitions::EntryKindType::DEPOSIT, 100, 1700, getWallTime()));
    const LedgerMessages::StatementResponse seventeen(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                      lines,
                                                      true);
    if (Settings::MaximumArraySize < 17) {
        REQUIRE_FALSE(seventeen.getValid());
        REQUIRE(seventeen.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    } else {
        REQUIRE(seventeen.getValid());
        REQUIRE(LedgerMessages::StatementResponse(seventeen.getBytes().data(),
                                                  seventeen.getBytes().size())
                    .getValid());
    }

    // check 101 lines in a build that writes them (the reader refuses more lines than a page)
    if (Settings::MaximumArraySize > LedgerSettings::MAXIMUM_STATEMENT_LINE_COUNT
        && Settings::MaximumBinarySize > 2 * LedgerSettings::MAXIMUM_STATEMENT_LINE_COUNT * 50) {
        const std::vector<AccountBook::StatementLine>
            manyLines(LedgerSettings::MAXIMUM_STATEMENT_LINE_COUNT + 1, lines.at(0));
        const LedgerMessages::StatementResponse
            tooMany(LedgerDefinitions::LedgerStatusType::ACCEPTED, manyLines, false);
        REQUIRE(tooMany.getValid());
        REQUIRE(
            LedgerMessages::StatementResponse(tooMany.getBytes().data(), tooMany.getBytes().size())
                .getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        const std::vector<AccountBook::StatementLine>
            pageLines(LedgerSettings::MAXIMUM_STATEMENT_LINE_COUNT, lines.at(0));
        const LedgerMessages::StatementResponse page(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                     pageLines,
                                                     false);
        REQUIRE(LedgerMessages::StatementResponse(page.getBytes().data(), page.getBytes().size())
                    .getValid());
    }
}

TEST_CASE_METHOD(TestLedgerMessages,
                 "The sizes of the golden messages are the sizes of docs/PROTOCOL.md section 10",
                 "[LedgerMessages][testMeasuredSizes]")
{
    // check the measured sizes of the bodies, the table of the protocol chapter repeats them
    const std::map<std::string, size_t> sizes = {{"login_request", 36},
                                                 {"login_response", 58},
                                                 {"login_response_refused", 10},
                                                 {"open_account_request", 94},
                                                 {"deposit_request", 94},
                                                 {"withdraw_request", 94},
                                                 {"transfer_request", 103},
                                                 {"transfer_request_envelope", 120},
                                                 {"entry_response", 17},
                                                 {"entry_response_refused", 17},
                                                 {"balance_request", 62},
                                                 {"balance_response", 30},
                                                 {"statement_request", 64},
                                                 {"statement_response", 82},
                                                 {"statement_response_empty", 4},
                                                 {"hold_request", 68},
                                                 {"credit_request", 60},
                                                 {"settle_request", 37},
                                                 {"reverse_request", 37},
                                                 {"audit_range_request", 3},
                                                 {"audit_range_response", 308},
                                                 {"audit_record", 147},
                                                 {"audit_head", 44},
                                                 {"audit_entry", 110},
                                                 {"audit_entry_open", 120},
                                                 {"audit_entry_hold", 98}};
    std::for_each(sizes.cbegin(),
                  sizes.cend(),
                  [](const std::pair<const std::string, size_t> &measuredSize) {
                      INFO(measuredSize.first);
                      REQUIRE(readGoldenFile(measuredSize.first).size() == measuredSize.second);
                  });
}
