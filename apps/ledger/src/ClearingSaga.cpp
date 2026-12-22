#include "../include/ClearingSaga.h"

#include <msgpack.hpp>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Settings.h"
#include "../../../message/include/MessageReader.h"
#include "../../../message/include/MessageWriter.h"
#include "../../../security/include/Crypto.h"
#include "../include/LedgerSettings.h"

namespace netcom::ClearingSaga {

namespace {

/*
 * Get whether a ledger status is one that a saga step may end with, so the status of the log is a known one.
 */
[[nodiscard]] bool getStatusKnown(const uint8_t ledgerStatusType)
{
    // status must be one of the list, the converter answers UNKNOWN for a value outside it
    const LedgerDefinitions::LedgerStatusType readLedgerStatusType
        = LedgerDefinitions::toLedgerStatusType(ledgerStatusType);
    return LedgerDefinitions::fromLedgerStatusType(readLedgerStatusType) == ledgerStatusType;
}

/*
 * Get whether a saga state is one of the list and not UNKNOWN.
 */
[[nodiscard]] bool getStateKnown(const uint8_t sagaStateType)
{
    // state must be one of the list
    const SagaStateType readSagaStateType = static_cast<SagaStateType>(sagaStateType);
    switch (readSagaStateType) {
    case SagaStateType::STARTED:
    case SagaStateType::HELD:
    case SagaStateType::CREDITED:
    case SagaStateType::SETTLED:
    case SagaStateType::REVERSING:
    case SagaStateType::REVERSED:
    case SagaStateType::FAILED: {
        return true;
    }
    case SagaStateType::UNKNOWN:
    default: {
        return false;
    }
    }
}

/*
 * Get the zero amount in the currency of an amount, the balance of a refusal.
 */
[[nodiscard]] Money::Money getZeroMoney(const Money::Money &money)
{
    // expose zero of the currency
    return Money::Money(0, money.getCurrencyCode());
}

/*
 * Read a money field of a saga record that must be a valid money extension.
 */
[[nodiscard]] bool readMoneyField(const msgpack::object &object, Money::Money &money)
{
    // field must be the money extension of the protocol
    std::vector<uint8_t> moneyBytes;
    if (!MessageReader::readExtension(object, Definitions::MONEY_EXTENSION_TYPE, moneyBytes)) {
        return false;
    }

    // bytes must hold an amount and a known currency
    Money::Money readMoney;
    if (Money::readMoney(moneyBytes.data(), moneyBytes.size(), readMoney)
        != Money::MoneyStatusType::VALID) {
        return false;
    }

    // keep the money
    money = readMoney;
    return true;
}

/*
 * Write a money field of a saga record as the money extension.
 */
void writeMoneyField(MessageWriter::MessageWriter &messageWriter, const Money::Money &money)
{
    // write the 11 bytes of the money extension
    const std::vector<uint8_t> moneyBytes = money.getBytes();
    messageWriter.writeExtension(Definitions::MONEY_EXTENSION_TYPE,
                                 moneyBytes.data(),
                                 moneyBytes.size());
}

/*
 * Read a string field of a saga record that is not empty and not longer than the maximum.
 */
[[nodiscard]] bool readNameField(const msgpack::object &object,
                                 const size_t maximumLength,
                                 std::string &name)
{
    // name must be text of one to the maximum bytes
    std::string readName;
    if (!MessageReader::readString(object, maximumLength, readName) || readName.empty()) {
        return false;
    }

    // keep the name
    name = readName;
    return true;
}

} // namespace

std::string_view fromSagaStateType(const SagaStateType sagaStateType)
{
    switch (sagaStateType) {
    case SagaStateType::STARTED: {
        return {"started"};
    }
    case SagaStateType::HELD: {
        return {"held"};
    }
    case SagaStateType::CREDITED: {
        return {"credited"};
    }
    case SagaStateType::SETTLED: {
        return {"settled"};
    }
    case SagaStateType::REVERSING: {
        return {"reversing"};
    }
    case SagaStateType::REVERSED: {
        return {"reversed"};
    }
    case SagaStateType::FAILED: {
        return {"failed"};
    }
    case SagaStateType::UNKNOWN:
    default: {
        return {"unknown"};
    }
    }
}

SagaStateType toSagaStateType(const std::string_view sagaStateType)
{
    if (sagaStateType == std::string_view("started")) {
        return SagaStateType::STARTED;
    }
    if (sagaStateType == std::string_view("held")) {
        return SagaStateType::HELD;
    }
    if (sagaStateType == std::string_view("credited")) {
        return SagaStateType::CREDITED;
    }
    if (sagaStateType == std::string_view("settled")) {
        return SagaStateType::SETTLED;
    }
    if (sagaStateType == std::string_view("reversing")) {
        return SagaStateType::REVERSING;
    }
    if (sagaStateType == std::string_view("reversed")) {
        return SagaStateType::REVERSED;
    }
    if (sagaStateType == std::string_view("failed")) {
        return SagaStateType::FAILED;
    }
    return SagaStateType::UNKNOWN;
}

std::string_view fromSagaStepType(const SagaStepType sagaStepType)
{
    switch (sagaStepType) {
    case SagaStepType::NONE: {
        return {"none"};
    }
    case SagaStepType::HOLD: {
        return {"hold"};
    }
    case SagaStepType::CREDIT: {
        return {"credit"};
    }
    case SagaStepType::SETTLE: {
        return {"settle"};
    }
    case SagaStepType::REVERSE: {
        return {"reverse"};
    }
    case SagaStepType::UNKNOWN:
    default: {
        return {"unknown"};
    }
    }
}

SagaStepType toSagaStepType(const std::string_view sagaStepType)
{
    if (sagaStepType == std::string_view("none")) {
        return SagaStepType::NONE;
    }
    if (sagaStepType == std::string_view("hold")) {
        return SagaStepType::HOLD;
    }
    if (sagaStepType == std::string_view("credit")) {
        return SagaStepType::CREDIT;
    }
    if (sagaStepType == std::string_view("settle")) {
        return SagaStepType::SETTLE;
    }
    if (sagaStepType == std::string_view("reverse")) {
        return SagaStepType::REVERSE;
    }
    return SagaStepType::UNKNOWN;
}

std::vector<uint8_t> getSagaRecordBytes(const SagaRecord &sagaRecord)
{
    // write the fields in wire order
    static constexpr uint32_t fieldCount = 16;
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(fieldCount);
    messageWriter.writeUint(sagaRecord.sagaId);
    messageWriter.writeBinary(sagaRecord.holdKey.data(), sagaRecord.holdKey.size());
    messageWriter.writeString(sagaRecord.scope);
    messageWriter.writeBinary(sagaRecord.requestKey.data(), sagaRecord.requestKey.size());
    messageWriter.writeBinary(sagaRecord.fingerprint.data(), sagaRecord.fingerprint.size());
    messageWriter.writeString(sagaRecord.ownerName);
    messageWriter.writeString(sagaRecord.fromAccountName);
    messageWriter.writeUint(sagaRecord.fromShardIndex);
    messageWriter.writeString(sagaRecord.toAccountName);
    messageWriter.writeUint(sagaRecord.toShardIndex);
    writeMoneyField(messageWriter, sagaRecord.amount);
    messageWriter.writeUint(static_cast<uint8_t>(sagaRecord.sagaStateType));
    messageWriter.writeUint(LedgerDefinitions::fromLedgerStatusType(sagaRecord.ledgerStatusType));
    messageWriter.writeUint(sagaRecord.entryId);
    writeMoneyField(messageWriter, sagaRecord.balance);
    messageWriter.writeTimestamp(sagaRecord.wallTime);

    // expose the bytes, empty when a field was above a limit
    return messageWriter.getBytes();
}

bool readSagaRecord(const uint8_t *data, const size_t size, SagaRecord &sagaRecord)
{
    // bytes must be an array of exactly the fields of the record
    static constexpr size_t fieldCount = 16;
    MessageReader::MessageReader messageReader;
    if (messageReader.open(data, size) != Definitions::MessageStatusType::DECODED) {
        return false;
    }
    std::vector<msgpack::object> elements;
    if (!MessageReader::readArray(messageReader.getObject(), fieldCount, elements)
        || elements.size() != fieldCount) {
        return false;
    }

    // read the fields in wire order
    SagaRecord readRecord;
    uint64_t readFromShardIndex = 0;
    uint64_t readToShardIndex = 0;
    uint8_t readSagaStateType = 0;
    uint8_t readLedgerStatusType = 0;
    std::vector<uint8_t> readHoldKey;
    std::vector<uint8_t> readRequestKey;
    std::vector<uint8_t> readFingerprint;
    if (!MessageReader::readUint64(elements[0], readRecord.sagaId)
        || !MessageReader::readBinary(elements[1], Settings::MaximumBinarySize, readHoldKey)
        || !MessageReader::readString(elements[2], Settings::MaximumStringSize, readRecord.scope)
        || !MessageReader::readBinary(elements[3], Settings::MaximumBinarySize, readRequestKey)
        || !MessageReader::readBinary(elements[4], Settings::MaximumBinarySize, readFingerprint)
        || !MessageReader::readString(elements[5],
                                      LedgerSettings::MAXIMUM_USER_NAME_LENGTH,
                                      readRecord.ownerName)
        || !readNameField(elements[6],
                          LedgerSettings::MAXIMUM_ACCOUNT_NAME_LENGTH,
                          readRecord.fromAccountName)
        || !MessageReader::readUint64(elements[7], readFromShardIndex)
        || !readNameField(elements[8],
                          LedgerSettings::MAXIMUM_ACCOUNT_NAME_LENGTH,
                          readRecord.toAccountName)
        || !MessageReader::readUint64(elements[9], readToShardIndex)
        || !readMoneyField(elements[10], readRecord.amount)
        || !MessageReader::readUint8(elements[11], readSagaStateType)
        || !MessageReader::readUint8(elements[12], readLedgerStatusType)
        || !MessageReader::readUint64(elements[13], readRecord.entryId)
        || !readMoneyField(elements[14], readRecord.balance)
        || !MessageReader::readTimestamp(elements[15], readRecord.wallTime)) {
        return false;
    }

    // keys must have the sizes of the protocol and the fingerprint the size of a hash
    if (readHoldKey.size() != LedgerDefinitions::HOLD_KEY_SIZE
        || readRequestKey.size() != LedgerDefinitions::REQUEST_KEY_SIZE
        || readFingerprint.size() != LedgerDefinitions::HASH_SIZE) {
        return false;
    }

    // state and status must be ones of the lists, the shards must be ones of the ring
    if (!getStateKnown(readSagaStateType) || !getStatusKnown(readLedgerStatusType)
        || readFromShardIndex >= LedgerSettings::MAXIMUM_SHARD_COUNT
        || readToShardIndex >= LedgerSettings::MAXIMUM_SHARD_COUNT) {
        return false;
    }

    // keep the record
    readRecord.holdKey = readHoldKey;
    readRecord.requestKey = readRequestKey;
    readRecord.fingerprint = readFingerprint;
    readRecord.fromShardIndex = static_cast<size_t>(readFromShardIndex);
    readRecord.toShardIndex = static_cast<size_t>(readToShardIndex);
    readRecord.sagaStateType = static_cast<SagaStateType>(readSagaStateType);
    readRecord.ledgerStatusType = LedgerDefinitions::toLedgerStatusType(readLedgerStatusType);
    sagaRecord = readRecord;

    // record read successfully
    return true;
}

std::vector<uint8_t> getStepRequestKey(const std::vector<uint8_t> &holdKey,
                                       const SagaStepType sagaStepType)
{
    // hash the hold key and the step, so every step of a saga has a key of its own
    std::vector<uint8_t> hashInput = holdKey;
    hashInput.push_back(static_cast<uint8_t>(sagaStepType));
    std::vector<uint8_t> hash;
    if (!Crypto::getHash(hashInput.data(), hashInput.size(), hash)) {
        return {};
    }

    // expose the first bytes, the size of a request key
    hash.resize(LedgerDefinitions::REQUEST_KEY_SIZE);
    return hash;
}

ClearingSaga::ClearingSaga(const SagaRecord &sagaRecord)
    : sagaRecord(sagaRecord)
    , attemptCount(0)
{}

ClearingSaga::~ClearingSaga() {}

SagaStepType ClearingSaga::getNextStepType() const
{
    // the state names the step that follows
    switch (this->sagaRecord.sagaStateType) {
    case SagaStateType::STARTED: {
        return SagaStepType::HOLD;
    }
    case SagaStateType::HELD: {
        return SagaStepType::CREDIT;
    }
    case SagaStateType::CREDITED: {
        return SagaStepType::SETTLE;
    }
    case SagaStateType::REVERSING: {
        return SagaStepType::REVERSE;
    }
    case SagaStateType::SETTLED:
    case SagaStateType::REVERSED:
    case SagaStateType::FAILED: {
        return SagaStepType::NONE;
    }
    case SagaStateType::UNKNOWN:
    default: {
        return SagaStepType::UNKNOWN;
    }
    }
}

bool ClearingSaga::onReceivedStepResult(const SagaStepType sagaStepType,
                                        const LedgerDefinitions::LedgerStatusType ledgerStatusType,
                                        const uint64_t entryId,
                                        const Money::Money &balance,
                                        const std::chrono::milliseconds wallTime)
{
    // answer must belong to the step that the saga waits for
    if (sagaStepType != this->getNextStepType() || sagaStepType == SagaStepType::NONE
        || sagaStepType == SagaStepType::UNKNOWN) {
        return false;
    }

    // a transient answer keeps the state, the step is sent again
    if (ledgerStatusType == LedgerDefinitions::LedgerStatusType::UNKNOWN
        || LedgerDefinitions::getStatusTransient(ledgerStatusType)) {
        return false;
    }

    // every step is accepted or refused for good from here on
    const bool accepted = ledgerStatusType == LedgerDefinitions::LedgerStatusType::ACCEPTED;
    switch (this->sagaRecord.sagaStateType) {
    case SagaStateType::STARTED: {
        // a refused hold fails the transfer, nothing was moved
        this->sagaRecord.sagaStateType = accepted ? SagaStateType::HELD : SagaStateType::FAILED;
        this->sagaRecord.ledgerStatusType = accepted ? LedgerDefinitions::LedgerStatusType::UNKNOWN
                                                     : ledgerStatusType;
        break;
    }
    case SagaStateType::HELD: {
        // a refused credit releases the hold and keeps its refusal for the client
        this->sagaRecord.sagaStateType = accepted ? SagaStateType::CREDITED
                                                  : SagaStateType::REVERSING;
        this->sagaRecord.ledgerStatusType = accepted ? LedgerDefinitions::LedgerStatusType::UNKNOWN
                                                     : ledgerStatusType;
        break;
    }
    case SagaStateType::CREDITED: {
        // a refused settlement is a stuck saga, the credit stands and the money is never released
        if (!accepted) {
            return false;
        }
        this->sagaRecord.sagaStateType = SagaStateType::SETTLED;
        this->sagaRecord.ledgerStatusType = LedgerDefinitions::LedgerStatusType::ACCEPTED;
        this->sagaRecord.entryId = entryId;
        this->sagaRecord.balance = balance;
        break;
    }
    case SagaStateType::REVERSING: {
        // a refused reversal is a stuck saga, the hold stays until an operator decides
        if (!accepted) {
            return false;
        }
        this->sagaRecord.sagaStateType = SagaStateType::REVERSED;
        break;
    }
    case SagaStateType::SETTLED:
    case SagaStateType::REVERSED:
    case SagaStateType::FAILED:
    case SagaStateType::UNKNOWN:
    default: {
        return false;
    }
    }

    // a refusal ends with entry id 0 and zero in the currency of the transfer
    if (this->sagaRecord.sagaStateType != SagaStateType::SETTLED) {
        this->sagaRecord.entryId = 0;
        this->sagaRecord.balance = getZeroMoney(this->sagaRecord.amount);
    }

    // the new state starts with no attempts
    this->sagaRecord.wallTime = wallTime;
    this->attemptCount = 0;

    // state changed successfully
    return true;
}

uint32_t ClearingSaga::onSentStep()
{
    // count the attempt
    ++this->attemptCount;

    // expose the attempts so far
    return this->attemptCount;
}

const SagaRecord &ClearingSaga::getSagaRecord() const
{
    // expose the record
    return this->sagaRecord;
}

bool ClearingSaga::getEnded() const
{
    // expose whether no step is left
    return this->getNextStepType() == SagaStepType::NONE;
}

uint32_t ClearingSaga::getAttemptCount() const
{
    // expose the attempts of the next step
    return this->attemptCount;
}

} // namespace netcom::ClearingSaga
