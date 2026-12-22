#include "../include/LedgerMessages.h"

#include <algorithm>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Settings.h"
#include "../../../message/include/MessageReader.h"
#include "../../../message/include/MessageWriter.h"
#include "../include/LedgerSettings.h"

namespace netcom::LedgerMessages {

namespace {

/*
 * Get the result of writing the fields of a message and keep the written bytes when it succeeded.
 * The fields are written when every money of the message is of the currency table.
 */
Definitions::MessageStatusType getBuiltMessageStatusType(
    const MessageWriter::MessageWriter &messageWriter,
    const bool fieldsWritten,
    std::vector<uint8_t> &bytes)
{
    // fields must be within the limits
    if (!messageWriter.getValid()) {
        bytes.clear();
        return Definitions::MessageStatusType::LIMIT_EXCEEDED;
    }

    // money must have a currency of the table
    if (!fieldsWritten) {
        bytes.clear();
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // keep the bytes
    bytes = messageWriter.getBytes();

    // message built successfully
    return Definitions::MessageStatusType::DECODED;
}

/*
 * Get the result of writing the fields of a message without money.
 */
Definitions::MessageStatusType getBuiltMessageStatusType(
    const MessageWriter::MessageWriter &messageWriter, std::vector<uint8_t> &bytes)
{
    // every field is written when the writer is valid
    return getBuiltMessageStatusType(messageWriter, true, bytes);
}

/*
 * Get the result of decoding the bytes of a message as an array of at least the field count.
 */
Definitions::MessageStatusType getOpenedMessageStatusType(const uint8_t *data,
                                                          const size_t size,
                                                          const size_t fieldCount,
                                                          std::vector<msgpack::object> &elements,
                                                          MessageReader::MessageReader &messageReader)
{
    // bytes must be a message
    const Definitions::MessageStatusType openedMessageStatusType = messageReader.open(data, size);
    if (openedMessageStatusType != Definitions::MessageStatusType::DECODED) {
        return openedMessageStatusType;
    }

    // message must be an array that holds the fields
    if (!MessageReader::readArray(messageReader.getObject(), fieldCount, elements)) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // message opened successfully
    return Definitions::MessageStatusType::DECODED;
}

/*
 * Write binary bytes of a vector.
 */
void writeBinary(MessageWriter::MessageWriter &messageWriter, const std::vector<uint8_t> &value)
{
    // write the bytes of the vector, an empty one too
    messageWriter.writeBinary(value.data(), value.size());
}

/*
 * Write money as the extension 1, money of an unknown currency is not written and marks the fields.
 */
void writeMoney(MessageWriter::MessageWriter &messageWriter,
                const Money::Money &money,
                bool &fieldsWritten)
{
    // only money of the currency table has bytes
    const std::vector<uint8_t> moneyBytes = money.getBytes();
    if (moneyBytes.empty()) {
        fieldsWritten = false;
        messageWriter.writeNil();
        return;
    }
    messageWriter.writeExtension(Definitions::MONEY_EXTENSION_TYPE,
                                 moneyBytes.data(),
                                 moneyBytes.size());
}

/*
 * Read binary bytes of exactly the size.
 */
bool readSizedBinary(const msgpack::object &object, const size_t size, std::vector<uint8_t> &value)
{
    // binary must have exactly the size
    std::vector<uint8_t> readValue;
    if (!MessageReader::readBinary(object, size, readValue) || readValue.size() != size) {
        return false;
    }
    value = readValue;
    return true;
}

/*
 * Read the key of a hold, empty or exactly the hold key size.
 */
bool readHoldKey(const msgpack::object &object, std::vector<uint8_t> &value)
{
    // key must be empty or of the hold key size
    std::vector<uint8_t> readValue;
    if (!MessageReader::readBinary(object, LedgerDefinitions::HOLD_KEY_SIZE, readValue)
        || (!readValue.empty() && readValue.size() != LedgerDefinitions::HOLD_KEY_SIZE)) {
        return false;
    }
    value = readValue;
    return true;
}

/*
 * Read a ledger status that the protocol knows, 0 and values outside the list are refused.
 */
bool readStatusField(const msgpack::object &object, LedgerDefinitions::LedgerStatusType &value)
{
    // status is an unsigned integer of at most 255
    uint8_t readValue = 0;
    if (!MessageReader::readUint8(object, readValue)) {
        return false;
    }
    const LedgerDefinitions::LedgerStatusType ledgerStatusType
        = LedgerDefinitions::toLedgerStatusType(readValue);
    if (ledgerStatusType == LedgerDefinitions::LedgerStatusType::UNKNOWN) {
        return false;
    }
    value = ledgerStatusType;
    return true;
}

/*
 * Read an entry kind that the protocol knows.
 */
bool readEntryKindType(const msgpack::object &object, LedgerDefinitions::EntryKindType &value)
{
    // entry kind is an unsigned integer of at most 255
    uint8_t readValue = 0;
    if (!MessageReader::readUint8(object, readValue)) {
        return false;
    }
    const LedgerDefinitions::EntryKindType entryKindType = LedgerDefinitions::toEntryKindType(
        readValue);
    if (entryKindType == LedgerDefinitions::EntryKindType::UNKNOWN) {
        return false;
    }
    value = entryKindType;
    return true;
}

/*
 * Read money from the extension 1, a size, letters or currency that Money refuses are refused.
 */
bool readMoneyField(const msgpack::object &object, Money::Money &value)
{
    // the extension must hold the 11 bytes of money
    std::vector<uint8_t> moneyBytes;
    if (!MessageReader::readExtension(object, Definitions::MONEY_EXTENSION_TYPE, moneyBytes)) {
        return false;
    }
    return Money::readMoney(moneyBytes.data(), moneyBytes.size(), value)
           == Money::MoneyStatusType::VALID;
}

/*
 * Write one line of a statement.
 */
void writeStatementLine(MessageWriter::MessageWriter &messageWriter,
                        const AccountBook::StatementLine &statementLine,
                        bool &fieldsWritten)
{
    // line fields in wire order
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::STATEMENT_LINE_FIELD_COUNT));
    messageWriter.writeUint(statementLine.entryId);
    messageWriter.writeUint(LedgerDefinitions::fromEntryKindType(statementLine.entryKindType));
    writeMoney(messageWriter, statementLine.amount, fieldsWritten);
    writeMoney(messageWriter, statementLine.balanceAfter, fieldsWritten);
    messageWriter.writeTimestamp(statementLine.wallTime);
}

/*
 * Read one line of a statement.
 */
bool readStatementLine(const msgpack::object &object, AccountBook::StatementLine &statementLine)
{
    // line is an array of its fields, newer fields are ignored
    std::vector<msgpack::object> elements;
    if (!MessageReader::readArray(object, LedgerDefinitions::STATEMENT_LINE_FIELD_COUNT, elements)) {
        return false;
    }

    // read the fields in wire order
    AccountBook::StatementLine decodedLine;
    if (!MessageReader::readUint64(elements[0], decodedLine.entryId)
        || !readEntryKindType(elements[1], decodedLine.entryKindType)
        || !readMoneyField(elements[2], decodedLine.amount)
        || !readMoneyField(elements[3], decodedLine.balanceAfter)
        || !MessageReader::readTimestamp(elements[4], decodedLine.wallTime)) {
        return false;
    }
    statementLine = decodedLine;
    return true;
}

/*
 * Read one posting of an audit entry.
 */
bool readPosting(const msgpack::object &object, AccountBook::Posting &posting)
{
    // posting is an array of its fields, newer fields are ignored
    std::vector<msgpack::object> elements;
    if (!MessageReader::readArray(object, LedgerDefinitions::POSTING_FIELD_COUNT, elements)) {
        return false;
    }

    // read the fields in wire order
    AccountBook::Posting decodedPosting;
    if (!MessageReader::readString(elements[0],
                                   Settings::MaximumStringSize,
                                   decodedPosting.accountName)
        || !MessageReader::readInt64(elements[1], decodedPosting.amount)) {
        return false;
    }
    posting = decodedPosting;
    return true;
}

/*
 * Read one sealed record of an audit range and append it to the records.
 */
bool readAuditRecord(const msgpack::object &object, std::vector<AuditRecord> &auditRecords)
{
    // record is an array of its fields, newer fields are ignored
    std::vector<msgpack::object> elements;
    if (!MessageReader::readArray(object, LedgerDefinitions::AUDIT_RECORD_FIELD_COUNT, elements)) {
        return false;
    }

    // read the fields in wire order
    std::vector<uint8_t> readEntryBytes;
    std::vector<uint8_t> readRecordHash;
    if (!MessageReader::readBinary(elements[0], Settings::MaximumBinarySize, readEntryBytes)
        || !readSizedBinary(elements[1], LedgerDefinitions::HASH_SIZE, readRecordHash)) {
        return false;
    }

    // the record builds its own bytes
    const AuditRecord auditRecord(readEntryBytes, readRecordHash);
    if (!auditRecord.getValid()) {
        return false;
    }
    auditRecords.push_back(auditRecord);
    return true;
}

} // namespace

LoginRequest::LoginRequest(const std::string &userName, const std::string &password)
    : GenericMessage()
    , userName(userName)
    , password(password)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::LOGIN_REQUEST_FIELD_COUNT));
    messageWriter.writeString(this->userName);
    messageWriter.writeString(this->password);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->userName.clear();
        this->password.clear();
    }
}

LoginRequest::LoginRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , userName()
    , password()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         LedgerDefinitions::LOGIN_REQUEST_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::string readUserName;
    std::string readPassword;
    if (!MessageReader::readString(elements[0],
                                   LedgerSettings::MAXIMUM_USER_NAME_LENGTH,
                                   readUserName)
        || !MessageReader::readString(elements[1],
                                      LedgerSettings::MAXIMUM_PASSWORD_LENGTH,
                                      readPassword)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->userName = readUserName;
    this->password = readPassword;
    this->bytes.assign(data, data + size);
}

std::string LoginRequest::getUserName() const
{
    // expose the name of the user
    return this->userName;
}

std::string LoginRequest::getPassword() const
{
    // expose the password of the user
    return this->password;
}

LoginResponse::LoginResponse(const LedgerDefinitions::LedgerStatusType ledgerStatusType,
                             const std::vector<uint8_t> &token,
                             const std::chrono::milliseconds expiryTime)
    : GenericMessage()
    , ledgerStatusType(ledgerStatusType)
    , token(token)
    , expiryTime(expiryTime)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::LOGIN_RESPONSE_FIELD_COUNT));
    messageWriter.writeUint(LedgerDefinitions::fromLedgerStatusType(this->ledgerStatusType));
    writeBinary(messageWriter, this->token);
    messageWriter.writeTimestamp(this->expiryTime);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->ledgerStatusType = LedgerDefinitions::LedgerStatusType::UNKNOWN;
        this->token.clear();
        this->expiryTime = std::chrono::milliseconds::zero();
    }
}

LoginResponse::LoginResponse(const uint8_t *data, const size_t size)
    : GenericMessage()
    , ledgerStatusType(LedgerDefinitions::LedgerStatusType::UNKNOWN)
    , token()
    , expiryTime(std::chrono::milliseconds::zero())
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, LedgerDefinitions::LOGIN_RESPONSE_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    LedgerDefinitions::LedgerStatusType readLedgerStatusType
        = LedgerDefinitions::LedgerStatusType::UNKNOWN;
    std::vector<uint8_t> readToken;
    std::chrono::milliseconds readExpiryTime = std::chrono::milliseconds::zero();
    if (!readStatusField(elements[0], readLedgerStatusType)
        || !MessageReader::readBinary(elements[1], LedgerSettings::MAXIMUM_TOKEN_SIZE, readToken)
        || !MessageReader::readTimestamp(elements[2], readExpiryTime)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->ledgerStatusType = readLedgerStatusType;
    this->token = readToken;
    this->expiryTime = readExpiryTime;
    this->bytes.assign(data, data + size);
}

LedgerDefinitions::LedgerStatusType LoginResponse::getLedgerStatusType() const
{
    // expose the ledger status of the answer
    return this->ledgerStatusType;
}

const std::vector<uint8_t> &LoginResponse::getToken() const
{
    // expose the session token
    return this->token;
}

std::chrono::milliseconds LoginResponse::getExpiryTime() const
{
    // expose the wall time at which the token expires
    return this->expiryTime;
}

OpenAccountRequest::OpenAccountRequest(const std::vector<uint8_t> &requestKey,
                                       const std::string &accountName,
                                       const Money::Money &openingAmount,
                                       const std::vector<uint8_t> &token)
    : GenericMessage()
    , requestKey(requestKey)
    , accountName(accountName)
    , openingAmount(openingAmount)
    , token(token)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    bool fieldsWritten = true;
    messageWriter.writeArray(
        static_cast<uint32_t>(LedgerDefinitions::OPEN_ACCOUNT_REQUEST_FIELD_COUNT));
    writeBinary(messageWriter, this->requestKey);
    messageWriter.writeString(this->accountName);
    writeMoney(messageWriter, this->openingAmount, fieldsWritten);
    writeBinary(messageWriter, this->token);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, fieldsWritten, this->bytes);
    if (!this->getValid()) {
        this->requestKey.clear();
        this->accountName.clear();
        this->openingAmount = Money::Money();
        this->token.clear();
    }
}

OpenAccountRequest::OpenAccountRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , requestKey()
    , accountName()
    , openingAmount()
    , token()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, LedgerDefinitions::OPEN_ACCOUNT_REQUEST_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::vector<uint8_t> readRequestKey;
    std::string readAccountName;
    Money::Money readOpeningAmount;
    std::vector<uint8_t> readToken;
    if (!readSizedBinary(elements[0], LedgerDefinitions::REQUEST_KEY_SIZE, readRequestKey)
        || !MessageReader::readString(elements[1], Settings::MaximumStringSize, readAccountName)
        || !readMoneyField(elements[2], readOpeningAmount)
        || !MessageReader::readBinary(elements[3], LedgerSettings::MAXIMUM_TOKEN_SIZE, readToken)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->requestKey = readRequestKey;
    this->accountName = readAccountName;
    this->openingAmount = readOpeningAmount;
    this->token = readToken;
    this->bytes.assign(data, data + size);
}

const std::vector<uint8_t> &OpenAccountRequest::getRequestKey() const
{
    // expose the idempotency key of the request
    return this->requestKey;
}

std::string OpenAccountRequest::getAccountName() const
{
    // expose the name of the account
    return this->accountName;
}

const Money::Money &OpenAccountRequest::getOpeningAmount() const
{
    // expose the opening amount and currency of the account
    return this->openingAmount;
}

const std::vector<uint8_t> &OpenAccountRequest::getToken() const
{
    // expose the session token
    return this->token;
}

std::vector<uint8_t> OpenAccountRequest::getContentBytes() const
{
    // write the fields without the token in wire order
    MessageWriter::MessageWriter messageWriter;
    bool fieldsWritten = true;
    messageWriter.writeArray(
        static_cast<uint32_t>(LedgerDefinitions::OPEN_ACCOUNT_REQUEST_FIELD_COUNT - 1));
    writeBinary(messageWriter, this->requestKey);
    messageWriter.writeString(this->accountName);
    writeMoney(messageWriter, this->openingAmount, fieldsWritten);

    // content of a request that was not built stays empty
    if (!fieldsWritten || !messageWriter.getValid()) {
        return {};
    }
    return messageWriter.getBytes();
}

DepositRequest::DepositRequest(const std::vector<uint8_t> &requestKey,
                               const std::string &accountName,
                               const Money::Money &amount,
                               const std::vector<uint8_t> &token)
    : GenericMessage()
    , requestKey(requestKey)
    , accountName(accountName)
    , amount(amount)
    , token(token)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    bool fieldsWritten = true;
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::DEPOSIT_REQUEST_FIELD_COUNT));
    writeBinary(messageWriter, this->requestKey);
    messageWriter.writeString(this->accountName);
    writeMoney(messageWriter, this->amount, fieldsWritten);
    writeBinary(messageWriter, this->token);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, fieldsWritten, this->bytes);
    if (!this->getValid()) {
        this->requestKey.clear();
        this->accountName.clear();
        this->amount = Money::Money();
        this->token.clear();
    }
}

DepositRequest::DepositRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , requestKey()
    , accountName()
    , amount()
    , token()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, LedgerDefinitions::DEPOSIT_REQUEST_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::vector<uint8_t> readRequestKey;
    std::string readAccountName;
    Money::Money readAmount;
    std::vector<uint8_t> readToken;
    if (!readSizedBinary(elements[0], LedgerDefinitions::REQUEST_KEY_SIZE, readRequestKey)
        || !MessageReader::readString(elements[1], Settings::MaximumStringSize, readAccountName)
        || !readMoneyField(elements[2], readAmount)
        || !MessageReader::readBinary(elements[3], LedgerSettings::MAXIMUM_TOKEN_SIZE, readToken)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->requestKey = readRequestKey;
    this->accountName = readAccountName;
    this->amount = readAmount;
    this->token = readToken;
    this->bytes.assign(data, data + size);
}

const std::vector<uint8_t> &DepositRequest::getRequestKey() const
{
    // expose the idempotency key of the request
    return this->requestKey;
}

std::string DepositRequest::getAccountName() const
{
    // expose the name of the account
    return this->accountName;
}

const Money::Money &DepositRequest::getAmount() const
{
    // expose the amount of the deposit
    return this->amount;
}

const std::vector<uint8_t> &DepositRequest::getToken() const
{
    // expose the session token
    return this->token;
}

std::vector<uint8_t> DepositRequest::getContentBytes() const
{
    // write the fields without the token in wire order
    MessageWriter::MessageWriter messageWriter;
    bool fieldsWritten = true;
    messageWriter.writeArray(
        static_cast<uint32_t>(LedgerDefinitions::DEPOSIT_REQUEST_FIELD_COUNT - 1));
    writeBinary(messageWriter, this->requestKey);
    messageWriter.writeString(this->accountName);
    writeMoney(messageWriter, this->amount, fieldsWritten);

    // content of a request that was not built stays empty
    if (!fieldsWritten || !messageWriter.getValid()) {
        return {};
    }
    return messageWriter.getBytes();
}

WithdrawRequest::WithdrawRequest(const std::vector<uint8_t> &requestKey,
                                 const std::string &accountName,
                                 const Money::Money &amount,
                                 const std::vector<uint8_t> &token)
    : GenericMessage()
    , requestKey(requestKey)
    , accountName(accountName)
    , amount(amount)
    , token(token)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    bool fieldsWritten = true;
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::WITHDRAW_REQUEST_FIELD_COUNT));
    writeBinary(messageWriter, this->requestKey);
    messageWriter.writeString(this->accountName);
    writeMoney(messageWriter, this->amount, fieldsWritten);
    writeBinary(messageWriter, this->token);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, fieldsWritten, this->bytes);
    if (!this->getValid()) {
        this->requestKey.clear();
        this->accountName.clear();
        this->amount = Money::Money();
        this->token.clear();
    }
}

WithdrawRequest::WithdrawRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , requestKey()
    , accountName()
    , amount()
    , token()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, LedgerDefinitions::WITHDRAW_REQUEST_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::vector<uint8_t> readRequestKey;
    std::string readAccountName;
    Money::Money readAmount;
    std::vector<uint8_t> readToken;
    if (!readSizedBinary(elements[0], LedgerDefinitions::REQUEST_KEY_SIZE, readRequestKey)
        || !MessageReader::readString(elements[1], Settings::MaximumStringSize, readAccountName)
        || !readMoneyField(elements[2], readAmount)
        || !MessageReader::readBinary(elements[3], LedgerSettings::MAXIMUM_TOKEN_SIZE, readToken)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->requestKey = readRequestKey;
    this->accountName = readAccountName;
    this->amount = readAmount;
    this->token = readToken;
    this->bytes.assign(data, data + size);
}

const std::vector<uint8_t> &WithdrawRequest::getRequestKey() const
{
    // expose the idempotency key of the request
    return this->requestKey;
}

std::string WithdrawRequest::getAccountName() const
{
    // expose the name of the account
    return this->accountName;
}

const Money::Money &WithdrawRequest::getAmount() const
{
    // expose the amount of the withdrawal
    return this->amount;
}

const std::vector<uint8_t> &WithdrawRequest::getToken() const
{
    // expose the session token
    return this->token;
}

std::vector<uint8_t> WithdrawRequest::getContentBytes() const
{
    // write the fields without the token in wire order
    MessageWriter::MessageWriter messageWriter;
    bool fieldsWritten = true;
    messageWriter.writeArray(
        static_cast<uint32_t>(LedgerDefinitions::WITHDRAW_REQUEST_FIELD_COUNT - 1));
    writeBinary(messageWriter, this->requestKey);
    messageWriter.writeString(this->accountName);
    writeMoney(messageWriter, this->amount, fieldsWritten);

    // content of a request that was not built stays empty
    if (!fieldsWritten || !messageWriter.getValid()) {
        return {};
    }
    return messageWriter.getBytes();
}

TransferRequest::TransferRequest(const std::vector<uint8_t> &requestKey,
                                 const std::string &fromAccountName,
                                 const std::string &toAccountName,
                                 const Money::Money &amount,
                                 const std::vector<uint8_t> &token)
    : GenericMessage()
    , requestKey(requestKey)
    , fromAccountName(fromAccountName)
    , toAccountName(toAccountName)
    , amount(amount)
    , token(token)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    bool fieldsWritten = true;
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::TRANSFER_REQUEST_FIELD_COUNT));
    writeBinary(messageWriter, this->requestKey);
    messageWriter.writeString(this->fromAccountName);
    messageWriter.writeString(this->toAccountName);
    writeMoney(messageWriter, this->amount, fieldsWritten);
    writeBinary(messageWriter, this->token);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, fieldsWritten, this->bytes);
    if (!this->getValid()) {
        this->requestKey.clear();
        this->fromAccountName.clear();
        this->toAccountName.clear();
        this->amount = Money::Money();
        this->token.clear();
    }
}

TransferRequest::TransferRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , requestKey()
    , fromAccountName()
    , toAccountName()
    , amount()
    , token()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, LedgerDefinitions::TRANSFER_REQUEST_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::vector<uint8_t> readRequestKey;
    std::string readFromAccountName;
    std::string readToAccountName;
    Money::Money readAmount;
    std::vector<uint8_t> readToken;
    if (!readSizedBinary(elements[0], LedgerDefinitions::REQUEST_KEY_SIZE, readRequestKey)
        || !MessageReader::readString(elements[1], Settings::MaximumStringSize, readFromAccountName)
        || !MessageReader::readString(elements[2], Settings::MaximumStringSize, readToAccountName)
        || !readMoneyField(elements[3], readAmount)
        || !MessageReader::readBinary(elements[4], LedgerSettings::MAXIMUM_TOKEN_SIZE, readToken)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->requestKey = readRequestKey;
    this->fromAccountName = readFromAccountName;
    this->toAccountName = readToAccountName;
    this->amount = readAmount;
    this->token = readToken;
    this->bytes.assign(data, data + size);
}

const std::vector<uint8_t> &TransferRequest::getRequestKey() const
{
    // expose the idempotency key of the request
    return this->requestKey;
}

std::string TransferRequest::getFromAccountName() const
{
    // expose the name of the source account
    return this->fromAccountName;
}

std::string TransferRequest::getToAccountName() const
{
    // expose the name of the target account
    return this->toAccountName;
}

const Money::Money &TransferRequest::getAmount() const
{
    // expose the amount of the transfer
    return this->amount;
}

const std::vector<uint8_t> &TransferRequest::getToken() const
{
    // expose the session token
    return this->token;
}

std::vector<uint8_t> TransferRequest::getContentBytes() const
{
    // write the fields without the token in wire order
    MessageWriter::MessageWriter messageWriter;
    bool fieldsWritten = true;
    messageWriter.writeArray(
        static_cast<uint32_t>(LedgerDefinitions::TRANSFER_REQUEST_FIELD_COUNT - 1));
    writeBinary(messageWriter, this->requestKey);
    messageWriter.writeString(this->fromAccountName);
    messageWriter.writeString(this->toAccountName);
    writeMoney(messageWriter, this->amount, fieldsWritten);

    // content of a request that was not built stays empty
    if (!fieldsWritten || !messageWriter.getValid()) {
        return {};
    }
    return messageWriter.getBytes();
}

EntryResponse::EntryResponse(const LedgerDefinitions::LedgerStatusType ledgerStatusType,
                             const uint64_t entryId,
                             const Money::Money &balance)
    : GenericMessage()
    , ledgerStatusType(ledgerStatusType)
    , entryId(entryId)
    , balance(balance)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    bool fieldsWritten = true;
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::ENTRY_RESPONSE_FIELD_COUNT));
    messageWriter.writeUint(LedgerDefinitions::fromLedgerStatusType(this->ledgerStatusType));
    messageWriter.writeUint(this->entryId);
    writeMoney(messageWriter, this->balance, fieldsWritten);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, fieldsWritten, this->bytes);
    if (!this->getValid()) {
        this->ledgerStatusType = LedgerDefinitions::LedgerStatusType::UNKNOWN;
        this->entryId = 0;
        this->balance = Money::Money();
    }
}

EntryResponse::EntryResponse(const uint8_t *data, const size_t size)
    : GenericMessage()
    , ledgerStatusType(LedgerDefinitions::LedgerStatusType::UNKNOWN)
    , entryId(0)
    , balance()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, LedgerDefinitions::ENTRY_RESPONSE_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    LedgerDefinitions::LedgerStatusType readLedgerStatusType
        = LedgerDefinitions::LedgerStatusType::UNKNOWN;
    uint64_t readEntryId = 0;
    Money::Money readBalance;
    if (!readStatusField(elements[0], readLedgerStatusType)
        || !MessageReader::readUint64(elements[1], readEntryId)
        || !readMoneyField(elements[2], readBalance)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->ledgerStatusType = readLedgerStatusType;
    this->entryId = readEntryId;
    this->balance = readBalance;
    this->bytes.assign(data, data + size);
}

LedgerDefinitions::LedgerStatusType EntryResponse::getLedgerStatusType() const
{
    // expose the ledger status of the answer
    return this->ledgerStatusType;
}

uint64_t EntryResponse::getEntryId() const
{
    // expose the id of the posted entry
    return this->entryId;
}

const Money::Money &EntryResponse::getBalance() const
{
    // expose the balance of the account after the entry
    return this->balance;
}

BalanceRequest::BalanceRequest(const std::string &accountName, const std::vector<uint8_t> &token)
    : GenericMessage()
    , accountName(accountName)
    , token(token)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::BALANCE_REQUEST_FIELD_COUNT));
    messageWriter.writeString(this->accountName);
    writeBinary(messageWriter, this->token);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->accountName.clear();
        this->token.clear();
    }
}

BalanceRequest::BalanceRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , accountName()
    , token()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, LedgerDefinitions::BALANCE_REQUEST_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::string readAccountName;
    std::vector<uint8_t> readToken;
    if (!MessageReader::readString(elements[0], Settings::MaximumStringSize, readAccountName)
        || !MessageReader::readBinary(elements[1], LedgerSettings::MAXIMUM_TOKEN_SIZE, readToken)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->accountName = readAccountName;
    this->token = readToken;
    this->bytes.assign(data, data + size);
}

std::string BalanceRequest::getAccountName() const
{
    // expose the name of the account
    return this->accountName;
}

const std::vector<uint8_t> &BalanceRequest::getToken() const
{
    // expose the session token
    return this->token;
}

BalanceResponse::BalanceResponse(const LedgerDefinitions::LedgerStatusType ledgerStatusType,
                                 const Money::Money &balance,
                                 const Money::Money &heldAmount)
    : GenericMessage()
    , ledgerStatusType(ledgerStatusType)
    , balance(balance)
    , heldAmount(heldAmount)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    bool fieldsWritten = true;
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::BALANCE_RESPONSE_FIELD_COUNT));
    messageWriter.writeUint(LedgerDefinitions::fromLedgerStatusType(this->ledgerStatusType));
    writeMoney(messageWriter, this->balance, fieldsWritten);
    writeMoney(messageWriter, this->heldAmount, fieldsWritten);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, fieldsWritten, this->bytes);
    if (!this->getValid()) {
        this->ledgerStatusType = LedgerDefinitions::LedgerStatusType::UNKNOWN;
        this->balance = Money::Money();
        this->heldAmount = Money::Money();
    }
}

BalanceResponse::BalanceResponse(const uint8_t *data, const size_t size)
    : GenericMessage()
    , ledgerStatusType(LedgerDefinitions::LedgerStatusType::UNKNOWN)
    , balance()
    , heldAmount()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, LedgerDefinitions::BALANCE_RESPONSE_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    LedgerDefinitions::LedgerStatusType readLedgerStatusType
        = LedgerDefinitions::LedgerStatusType::UNKNOWN;
    Money::Money readBalance;
    Money::Money readHeldAmount;
    if (!readStatusField(elements[0], readLedgerStatusType)
        || !readMoneyField(elements[1], readBalance)
        || !readMoneyField(elements[2], readHeldAmount)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->ledgerStatusType = readLedgerStatusType;
    this->balance = readBalance;
    this->heldAmount = readHeldAmount;
    this->bytes.assign(data, data + size);
}

LedgerDefinitions::LedgerStatusType BalanceResponse::getLedgerStatusType() const
{
    // expose the ledger status of the answer
    return this->ledgerStatusType;
}

const Money::Money &BalanceResponse::getBalance() const
{
    // expose the balance of the account
    return this->balance;
}

const Money::Money &BalanceResponse::getHeldAmount() const
{
    // expose the part of the balance that open holds keep
    return this->heldAmount;
}

StatementRequest::StatementRequest(const std::string &accountName,
                                   const uint64_t afterEntryId,
                                   const uint32_t maximumLineCount,
                                   const std::vector<uint8_t> &token)
    : GenericMessage()
    , accountName(accountName)
    , afterEntryId(afterEntryId)
    , maximumLineCount(maximumLineCount)
    , token(token)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(
        static_cast<uint32_t>(LedgerDefinitions::STATEMENT_REQUEST_FIELD_COUNT));
    messageWriter.writeString(this->accountName);
    messageWriter.writeUint(this->afterEntryId);
    messageWriter.writeUint(this->maximumLineCount);
    writeBinary(messageWriter, this->token);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->accountName.clear();
        this->afterEntryId = 0;
        this->maximumLineCount = 0;
        this->token.clear();
    }
}

StatementRequest::StatementRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , accountName()
    , afterEntryId(0)
    , maximumLineCount(0)
    , token()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, LedgerDefinitions::STATEMENT_REQUEST_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::string readAccountName;
    uint64_t readAfterEntryId = 0;
    uint32_t readMaximumLineCount = 0;
    std::vector<uint8_t> readToken;
    if (!MessageReader::readString(elements[0], Settings::MaximumStringSize, readAccountName)
        || !MessageReader::readUint64(elements[1], readAfterEntryId)
        || !MessageReader::readUint32(elements[2], readMaximumLineCount)
        || !MessageReader::readBinary(elements[3], LedgerSettings::MAXIMUM_TOKEN_SIZE, readToken)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->accountName = readAccountName;
    this->afterEntryId = readAfterEntryId;
    this->maximumLineCount = readMaximumLineCount;
    this->token = readToken;
    this->bytes.assign(data, data + size);
}

std::string StatementRequest::getAccountName() const
{
    // expose the name of the account
    return this->accountName;
}

uint64_t StatementRequest::getAfterEntryId() const
{
    // expose the entry id after which the page starts
    return this->afterEntryId;
}

uint32_t StatementRequest::getMaximumLineCount() const
{
    // expose the largest number of lines of the page
    return this->maximumLineCount;
}

const std::vector<uint8_t> &StatementRequest::getToken() const
{
    // expose the session token
    return this->token;
}

StatementResponse::StatementResponse(const LedgerDefinitions::LedgerStatusType ledgerStatusType,
                                     const std::vector<AccountBook::StatementLine> &statementLines,
                                     const bool more)
    : GenericMessage()
    , ledgerStatusType(ledgerStatusType)
    , statementLines(statementLines)
    , more(more)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    bool fieldsWritten = true;
    messageWriter.writeArray(
        static_cast<uint32_t>(LedgerDefinitions::STATEMENT_RESPONSE_FIELD_COUNT));
    messageWriter.writeUint(LedgerDefinitions::fromLedgerStatusType(this->ledgerStatusType));
    messageWriter.writeArray(static_cast<uint32_t>(this->statementLines.size()));
    std::for_each(this->statementLines.cbegin(),
                  this->statementLines.cend(),
                  [&messageWriter, &fieldsWritten](const AccountBook::StatementLine &statementLine) {
                      writeStatementLine(messageWriter, statementLine, fieldsWritten);
                  });
    messageWriter.writeBool(this->more);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, fieldsWritten, this->bytes);
    if (!this->getValid()) {
        this->ledgerStatusType = LedgerDefinitions::LedgerStatusType::UNKNOWN;
        this->statementLines.clear();
        this->more = false;
    }
}

StatementResponse::StatementResponse(const uint8_t *data, const size_t size)
    : GenericMessage()
    , ledgerStatusType(LedgerDefinitions::LedgerStatusType::UNKNOWN)
    , statementLines()
    , more(false)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, LedgerDefinitions::STATEMENT_RESPONSE_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    LedgerDefinitions::LedgerStatusType readLedgerStatusType
        = LedgerDefinitions::LedgerStatusType::UNKNOWN;
    std::vector<msgpack::object> lineObjects;
    bool readMore = false;
    if (!readStatusField(elements[0], readLedgerStatusType)
        || !MessageReader::readArray(elements[1], 0, lineObjects)
        || lineObjects.size() > LedgerSettings::MAXIMUM_STATEMENT_LINE_COUNT
        || !MessageReader::readBool(elements[2], readMore)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // read the lines in order
    std::vector<AccountBook::StatementLine> readStatementLines;
    readStatementLines.reserve(lineObjects.size());
    const bool linesRead = std::all_of(lineObjects.cbegin(),
                                       lineObjects.cend(),
                                       [&readStatementLines](const msgpack::object &lineObject) {
                                           AccountBook::StatementLine statementLine;
                                           if (!readStatementLine(lineObject, statementLine)) {
                                               return false;
                                           }
                                           readStatementLines.push_back(statementLine);
                                           return true;
                                       });
    if (!linesRead) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->ledgerStatusType = readLedgerStatusType;
    this->statementLines = readStatementLines;
    this->more = readMore;
    this->bytes.assign(data, data + size);
}

LedgerDefinitions::LedgerStatusType StatementResponse::getLedgerStatusType() const
{
    // expose the ledger status of the answer
    return this->ledgerStatusType;
}

const std::vector<AccountBook::StatementLine> &StatementResponse::getStatementLines() const
{
    // expose the lines of the page in entry id order
    return this->statementLines;
}

bool StatementResponse::getMore() const
{
    // expose the lines after this page exist
    return this->more;
}

HoldRequest::HoldRequest(const std::vector<uint8_t> &requestKey,
                         const std::vector<uint8_t> &holdKey,
                         const std::string &accountName,
                         const Money::Money &amount,
                         const std::string &ownerName)
    : GenericMessage()
    , requestKey(requestKey)
    , holdKey(holdKey)
    , accountName(accountName)
    , amount(amount)
    , ownerName(ownerName)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    bool fieldsWritten = true;
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::HOLD_REQUEST_FIELD_COUNT));
    writeBinary(messageWriter, this->requestKey);
    writeBinary(messageWriter, this->holdKey);
    messageWriter.writeString(this->accountName);
    writeMoney(messageWriter, this->amount, fieldsWritten);
    messageWriter.writeString(this->ownerName);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, fieldsWritten, this->bytes);
    if (!this->getValid()) {
        this->requestKey.clear();
        this->holdKey.clear();
        this->accountName.clear();
        this->amount = Money::Money();
        this->ownerName.clear();
    }
}

HoldRequest::HoldRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , requestKey()
    , holdKey()
    , accountName()
    , amount()
    , ownerName()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         LedgerDefinitions::HOLD_REQUEST_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::vector<uint8_t> readRequestKey;
    std::vector<uint8_t> readHoldKey;
    std::string readAccountName;
    Money::Money readAmount;
    std::string readOwnerName;
    if (!readSizedBinary(elements[0], LedgerDefinitions::REQUEST_KEY_SIZE, readRequestKey)
        || !readSizedBinary(elements[1], LedgerDefinitions::HOLD_KEY_SIZE, readHoldKey)
        || !MessageReader::readString(elements[2], Settings::MaximumStringSize, readAccountName)
        || !readMoneyField(elements[3], readAmount)
        || !MessageReader::readString(elements[4],
                                      LedgerSettings::MAXIMUM_USER_NAME_LENGTH,
                                      readOwnerName)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->requestKey = readRequestKey;
    this->holdKey = readHoldKey;
    this->accountName = readAccountName;
    this->amount = readAmount;
    this->ownerName = readOwnerName;
    this->bytes.assign(data, data + size);
}

const std::vector<uint8_t> &HoldRequest::getRequestKey() const
{
    // expose the idempotency key of the request
    return this->requestKey;
}

const std::vector<uint8_t> &HoldRequest::getHoldKey() const
{
    // expose the key of the hold
    return this->holdKey;
}

std::string HoldRequest::getAccountName() const
{
    // expose the name of the account
    return this->accountName;
}

const Money::Money &HoldRequest::getAmount() const
{
    // expose the amount to hold
    return this->amount;
}

std::string HoldRequest::getOwnerName() const
{
    // expose the user on whose behalf the money is held
    return this->ownerName;
}

CreditRequest::CreditRequest(const std::vector<uint8_t> &requestKey,
                             const std::vector<uint8_t> &holdKey,
                             const std::string &accountName,
                             const Money::Money &amount)
    : GenericMessage()
    , requestKey(requestKey)
    , holdKey(holdKey)
    , accountName(accountName)
    , amount(amount)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    bool fieldsWritten = true;
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::CREDIT_REQUEST_FIELD_COUNT));
    writeBinary(messageWriter, this->requestKey);
    writeBinary(messageWriter, this->holdKey);
    messageWriter.writeString(this->accountName);
    writeMoney(messageWriter, this->amount, fieldsWritten);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, fieldsWritten, this->bytes);
    if (!this->getValid()) {
        this->requestKey.clear();
        this->holdKey.clear();
        this->accountName.clear();
        this->amount = Money::Money();
    }
}

CreditRequest::CreditRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , requestKey()
    , holdKey()
    , accountName()
    , amount()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, LedgerDefinitions::CREDIT_REQUEST_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::vector<uint8_t> readRequestKey;
    std::vector<uint8_t> readHoldKey;
    std::string readAccountName;
    Money::Money readAmount;
    if (!readSizedBinary(elements[0], LedgerDefinitions::REQUEST_KEY_SIZE, readRequestKey)
        || !readSizedBinary(elements[1], LedgerDefinitions::HOLD_KEY_SIZE, readHoldKey)
        || !MessageReader::readString(elements[2], Settings::MaximumStringSize, readAccountName)
        || !readMoneyField(elements[3], readAmount)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->requestKey = readRequestKey;
    this->holdKey = readHoldKey;
    this->accountName = readAccountName;
    this->amount = readAmount;
    this->bytes.assign(data, data + size);
}

const std::vector<uint8_t> &CreditRequest::getRequestKey() const
{
    // expose the idempotency key of the request
    return this->requestKey;
}

const std::vector<uint8_t> &CreditRequest::getHoldKey() const
{
    // expose the key of the hold
    return this->holdKey;
}

std::string CreditRequest::getAccountName() const
{
    // expose the name of the account
    return this->accountName;
}

const Money::Money &CreditRequest::getAmount() const
{
    // expose the amount to credit
    return this->amount;
}

SettleRequest::SettleRequest(const std::vector<uint8_t> &requestKey,
                             const std::vector<uint8_t> &holdKey)
    : GenericMessage()
    , requestKey(requestKey)
    , holdKey(holdKey)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::SETTLE_REQUEST_FIELD_COUNT));
    writeBinary(messageWriter, this->requestKey);
    writeBinary(messageWriter, this->holdKey);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->requestKey.clear();
        this->holdKey.clear();
    }
}

SettleRequest::SettleRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , requestKey()
    , holdKey()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, LedgerDefinitions::SETTLE_REQUEST_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::vector<uint8_t> readRequestKey;
    std::vector<uint8_t> readHoldKey;
    if (!readSizedBinary(elements[0], LedgerDefinitions::REQUEST_KEY_SIZE, readRequestKey)
        || !readSizedBinary(elements[1], LedgerDefinitions::HOLD_KEY_SIZE, readHoldKey)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->requestKey = readRequestKey;
    this->holdKey = readHoldKey;
    this->bytes.assign(data, data + size);
}

const std::vector<uint8_t> &SettleRequest::getRequestKey() const
{
    // expose the idempotency key of the request
    return this->requestKey;
}

const std::vector<uint8_t> &SettleRequest::getHoldKey() const
{
    // expose the key of the hold
    return this->holdKey;
}

ReverseRequest::ReverseRequest(const std::vector<uint8_t> &requestKey,
                               const std::vector<uint8_t> &holdKey)
    : GenericMessage()
    , requestKey(requestKey)
    , holdKey(holdKey)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::REVERSE_REQUEST_FIELD_COUNT));
    writeBinary(messageWriter, this->requestKey);
    writeBinary(messageWriter, this->holdKey);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->requestKey.clear();
        this->holdKey.clear();
    }
}

ReverseRequest::ReverseRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , requestKey()
    , holdKey()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, LedgerDefinitions::REVERSE_REQUEST_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::vector<uint8_t> readRequestKey;
    std::vector<uint8_t> readHoldKey;
    if (!readSizedBinary(elements[0], LedgerDefinitions::REQUEST_KEY_SIZE, readRequestKey)
        || !readSizedBinary(elements[1], LedgerDefinitions::HOLD_KEY_SIZE, readHoldKey)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->requestKey = readRequestKey;
    this->holdKey = readHoldKey;
    this->bytes.assign(data, data + size);
}

const std::vector<uint8_t> &ReverseRequest::getRequestKey() const
{
    // expose the idempotency key of the request
    return this->requestKey;
}

const std::vector<uint8_t> &ReverseRequest::getHoldKey() const
{
    // expose the key of the hold
    return this->holdKey;
}

AuditEntry::AuditEntry(const std::string &shardName,
                       const uint64_t sequence,
                       const uint64_t entryId,
                       const AccountBook::BookEntry &bookEntry,
                       const std::chrono::milliseconds wallTime,
                       const std::string &scope,
                       const std::vector<uint8_t> &requestKey,
                       const std::string &ownerName)
    : GenericMessage()
    , shardName(shardName)
    , sequence(sequence)
    , entryId(entryId)
    , bookEntry(bookEntry)
    , wallTime(wallTime)
    , scope(scope)
    , requestKey(requestKey)
    , ownerName(ownerName)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    bool fieldsWritten = true;
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::AUDIT_ENTRY_FIELD_COUNT));
    messageWriter.writeString(this->shardName);
    messageWriter.writeUint(this->sequence);
    messageWriter.writeUint(this->entryId);
    messageWriter.writeUint(LedgerDefinitions::fromEntryKindType(this->bookEntry.entryKindType));
    messageWriter.writeString(this->bookEntry.accountName);
    messageWriter.writeString(this->bookEntry.currencyCode);
    writeMoney(messageWriter,
               Money::Money(this->bookEntry.amount, this->bookEntry.currencyCode),
               fieldsWritten);
    writeBinary(messageWriter, this->bookEntry.holdKey);
    messageWriter.writeArray(static_cast<uint32_t>(this->bookEntry.postings.size()));
    std::for_each(this->bookEntry.postings.cbegin(),
                  this->bookEntry.postings.cend(),
                  [&messageWriter](const AccountBook::Posting &posting) {
                      messageWriter.writeArray(
                          static_cast<uint32_t>(LedgerDefinitions::POSTING_FIELD_COUNT));
                      messageWriter.writeString(posting.accountName);
                      messageWriter.writeInt(posting.amount);
                  });
    messageWriter.writeTimestamp(this->wallTime);
    messageWriter.writeString(this->scope);
    writeBinary(messageWriter, this->requestKey);
    messageWriter.writeString(this->ownerName);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, fieldsWritten, this->bytes);
    if (!this->getValid()) {
        this->shardName.clear();
        this->sequence = 0;
        this->entryId = 0;
        this->bookEntry = AccountBook::BookEntry();
        this->wallTime = std::chrono::milliseconds::zero();
        this->scope.clear();
        this->requestKey.clear();
        this->ownerName.clear();
    }
}

AuditEntry::AuditEntry(const uint8_t *data, const size_t size)
    : GenericMessage()
    , shardName()
    , sequence(0)
    , entryId(0)
    , bookEntry()
    , wallTime(std::chrono::milliseconds::zero())
    , scope()
    , requestKey()
    , ownerName()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         LedgerDefinitions::AUDIT_ENTRY_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::string readShardName;
    uint64_t readSequence = 0;
    uint64_t readEntryId = 0;
    AccountBook::BookEntry readBookEntry;
    std::string readCurrencyCode;
    Money::Money readAmount;
    std::vector<msgpack::object> postingObjects;
    std::chrono::milliseconds readWallTime = std::chrono::milliseconds::zero();
    std::string readScope;
    std::vector<uint8_t> readRequestKey;
    std::string readOwnerName;
    if (!MessageReader::readString(elements[0], Settings::MaximumStringSize, readShardName)
        || !MessageReader::readUint64(elements[1], readSequence)
        || !MessageReader::readUint64(elements[2], readEntryId)
        || !readEntryKindType(elements[3], readBookEntry.entryKindType)
        || !MessageReader::readString(elements[4],
                                      Settings::MaximumStringSize,
                                      readBookEntry.accountName)
        || !MessageReader::readString(elements[5],
                                      LedgerDefinitions::CURRENCY_CODE_SIZE,
                                      readCurrencyCode)
        || !readMoneyField(elements[6], readAmount)
        || !readHoldKey(elements[7], readBookEntry.holdKey)
        || !MessageReader::readArray(elements[8], 0, postingObjects)
        || !MessageReader::readTimestamp(elements[9], readWallTime)
        || !MessageReader::readString(elements[10], Settings::MaximumStringSize, readScope)
        || !readSizedBinary(elements[11], LedgerDefinitions::REQUEST_KEY_SIZE, readRequestKey)
        || !MessageReader::readString(elements[12],
                                      LedgerSettings::MAXIMUM_USER_NAME_LENGTH,
                                      readOwnerName)
        || readAmount.getCurrencyCode() != readCurrencyCode) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // read the postings in order
    readBookEntry.currencyCode = readCurrencyCode;
    readBookEntry.amount = readAmount.getAmount();
    const bool postingsRead = std::all_of(postingObjects.cbegin(),
                                          postingObjects.cend(),
                                          [&readBookEntry](const msgpack::object &postingObject) {
                                              AccountBook::Posting posting;
                                              if (!readPosting(postingObject, posting)) {
                                                  return false;
                                              }
                                              readBookEntry.postings.push_back(posting);
                                              return true;
                                          });
    if (!postingsRead) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->shardName = readShardName;
    this->sequence = readSequence;
    this->entryId = readEntryId;
    this->bookEntry = readBookEntry;
    this->wallTime = readWallTime;
    this->scope = readScope;
    this->requestKey = readRequestKey;
    this->ownerName = readOwnerName;
    this->bytes.assign(data, data + size);
}

std::string AuditEntry::getShardName() const
{
    // expose the name of the shard
    return this->shardName;
}

uint64_t AuditEntry::getSequence() const
{
    // expose the sequence of the record in the chain of its shard
    return this->sequence;
}

uint64_t AuditEntry::getEntryId() const
{
    // expose the id of the entry on its shard
    return this->entryId;
}

const AccountBook::BookEntry &AuditEntry::getBookEntry() const
{
    // expose the entry with its postings
    return this->bookEntry;
}

std::chrono::milliseconds AuditEntry::getWallTime() const
{
    // expose the wall time of the entry
    return this->wallTime;
}

std::string AuditEntry::getScope() const
{
    // expose the idempotency scope of the request
    return this->scope;
}

const std::vector<uint8_t> &AuditEntry::getRequestKey() const
{
    // expose the idempotency key of the request
    return this->requestKey;
}

std::string AuditEntry::getOwnerName() const
{
    // expose the owner of an opened account
    return this->ownerName;
}

AuditRecord::AuditRecord(const std::vector<uint8_t> &entryBytes,
                         const std::vector<uint8_t> &recordHash)
    : GenericMessage()
    , entryBytes(entryBytes)
    , recordHash(recordHash)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::AUDIT_RECORD_FIELD_COUNT));
    writeBinary(messageWriter, this->entryBytes);
    writeBinary(messageWriter, this->recordHash);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->entryBytes.clear();
        this->recordHash.clear();
    }
}

AuditRecord::AuditRecord(const uint8_t *data, const size_t size)
    : GenericMessage()
    , entryBytes()
    , recordHash()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         LedgerDefinitions::AUDIT_RECORD_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::vector<uint8_t> readEntryBytes;
    std::vector<uint8_t> readRecordHash;
    if (!MessageReader::readBinary(elements[0], Settings::MaximumBinarySize, readEntryBytes)
        || !readSizedBinary(elements[1], LedgerDefinitions::HASH_SIZE, readRecordHash)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->entryBytes = readEntryBytes;
    this->recordHash = readRecordHash;
    this->bytes.assign(data, data + size);
}

const std::vector<uint8_t> &AuditRecord::getEntryBytes() const
{
    // expose the MessagePack bytes of the audit entry
    return this->entryBytes;
}

const std::vector<uint8_t> &AuditRecord::getRecordHash() const
{
    // expose the hash that chains the record to the one before
    return this->recordHash;
}

AuditHead::AuditHead(const std::string &shardName,
                     const uint64_t headSequence,
                     const std::vector<uint8_t> &headHash)
    : GenericMessage()
    , shardName(shardName)
    , headSequence(headSequence)
    , headHash(headHash)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(LedgerDefinitions::AUDIT_HEAD_FIELD_COUNT));
    messageWriter.writeString(this->shardName);
    messageWriter.writeUint(this->headSequence);
    writeBinary(messageWriter, this->headHash);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->shardName.clear();
        this->headSequence = 0;
        this->headHash.clear();
    }
}

AuditHead::AuditHead(const uint8_t *data, const size_t size)
    : GenericMessage()
    , shardName()
    , headSequence(0)
    , headHash()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         LedgerDefinitions::AUDIT_HEAD_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::string readShardName;
    uint64_t readHeadSequence = 0;
    std::vector<uint8_t> readHeadHash;
    if (!MessageReader::readString(elements[0], Settings::MaximumStringSize, readShardName)
        || !MessageReader::readUint64(elements[1], readHeadSequence)
        || !readSizedBinary(elements[2], LedgerDefinitions::HASH_SIZE, readHeadHash)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->shardName = readShardName;
    this->headSequence = readHeadSequence;
    this->headHash = readHeadHash;
    this->bytes.assign(data, data + size);
}

std::string AuditHead::getShardName() const
{
    // expose the name of the shard
    return this->shardName;
}

uint64_t AuditHead::getHeadSequence() const
{
    // expose the sequence of the newest record
    return this->headSequence;
}

const std::vector<uint8_t> &AuditHead::getHeadHash() const
{
    // expose the hash of the newest record
    return this->headHash;
}

AuditRangeRequest::AuditRangeRequest(const uint64_t firstSequence, const uint64_t lastSequence)
    : GenericMessage()
    , firstSequence(firstSequence)
    , lastSequence(lastSequence)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(
        static_cast<uint32_t>(LedgerDefinitions::AUDIT_RANGE_REQUEST_FIELD_COUNT));
    messageWriter.writeUint(this->firstSequence);
    messageWriter.writeUint(this->lastSequence);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->firstSequence = 0;
        this->lastSequence = 0;
    }
}

AuditRangeRequest::AuditRangeRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , firstSequence(0)
    , lastSequence(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, LedgerDefinitions::AUDIT_RANGE_REQUEST_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readFirstSequence = 0;
    uint64_t readLastSequence = 0;
    if (!MessageReader::readUint64(elements[0], readFirstSequence)
        || !MessageReader::readUint64(elements[1], readLastSequence)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->firstSequence = readFirstSequence;
    this->lastSequence = readLastSequence;
    this->bytes.assign(data, data + size);
}

uint64_t AuditRangeRequest::getFirstSequence() const
{
    // expose the first sequence of the range
    return this->firstSequence;
}

uint64_t AuditRangeRequest::getLastSequence() const
{
    // expose the last sequence of the range
    return this->lastSequence;
}

AuditRangeResponse::AuditRangeResponse(const LedgerDefinitions::LedgerStatusType ledgerStatusType,
                                       const std::vector<AuditRecord> &auditRecords,
                                       const uint64_t headSequence)
    : GenericMessage()
    , ledgerStatusType(ledgerStatusType)
    , auditRecords(auditRecords)
    , headSequence(headSequence)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(
        static_cast<uint32_t>(LedgerDefinitions::AUDIT_RANGE_RESPONSE_FIELD_COUNT));
    messageWriter.writeUint(LedgerDefinitions::fromLedgerStatusType(this->ledgerStatusType));
    messageWriter.writeArray(static_cast<uint32_t>(this->auditRecords.size()));
    std::for_each(this->auditRecords.cbegin(),
                  this->auditRecords.cend(),
                  [&messageWriter](const AuditRecord &auditRecord) {
                      messageWriter.writeArray(
                          static_cast<uint32_t>(LedgerDefinitions::AUDIT_RECORD_FIELD_COUNT));
                      writeBinary(messageWriter, auditRecord.getEntryBytes());
                      writeBinary(messageWriter, auditRecord.getRecordHash());
                  });
    messageWriter.writeUint(this->headSequence);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->ledgerStatusType = LedgerDefinitions::LedgerStatusType::UNKNOWN;
        this->auditRecords.clear();
        this->headSequence = 0;
    }
}

AuditRangeResponse::AuditRangeResponse(const uint8_t *data, const size_t size)
    : GenericMessage()
    , ledgerStatusType(LedgerDefinitions::LedgerStatusType::UNKNOWN)
    , auditRecords()
    , headSequence(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, LedgerDefinitions::AUDIT_RANGE_RESPONSE_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    LedgerDefinitions::LedgerStatusType readLedgerStatusType
        = LedgerDefinitions::LedgerStatusType::UNKNOWN;
    std::vector<msgpack::object> recordObjects;
    uint64_t readHeadSequence = 0;
    if (!readStatusField(elements[0], readLedgerStatusType)
        || !MessageReader::readArray(elements[1], 0, recordObjects)
        || recordObjects.size() > LedgerSettings::MAXIMUM_AUDIT_RANGE_COUNT
        || !MessageReader::readUint64(elements[2], readHeadSequence)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // read the sealed records in order
    std::vector<AuditRecord> readAuditRecords;
    readAuditRecords.reserve(recordObjects.size());
    const bool recordsRead = std::all_of(recordObjects.cbegin(),
                                         recordObjects.cend(),
                                         [&readAuditRecords](const msgpack::object &recordObject) {
                                             return readAuditRecord(recordObject, readAuditRecords);
                                         });
    if (!recordsRead) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->ledgerStatusType = readLedgerStatusType;
    this->auditRecords = readAuditRecords;
    this->headSequence = readHeadSequence;
    this->bytes.assign(data, data + size);
}

LedgerDefinitions::LedgerStatusType AuditRangeResponse::getLedgerStatusType() const
{
    // expose the ledger status of the answer
    return this->ledgerStatusType;
}

const std::vector<AuditRecord> &AuditRangeResponse::getAuditRecords() const
{
    // expose the sealed records in sequence order
    return this->auditRecords;
}

uint64_t AuditRangeResponse::getHeadSequence() const
{
    // expose the sequence of the newest record of the shard
    return this->headSequence;
}

} // namespace netcom::LedgerMessages
