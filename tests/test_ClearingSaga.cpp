#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/ledger/include/ClearingSaga.h"
#include "../apps/ledger/include/LedgerDefinitions.h"
#include "../apps/ledger/include/LedgerSettings.h"
#include "../apps/ledger/include/Money.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestClearingSaga
{
public:
    /*
     * Clearing saga test fixture.
     */
    TestClearingSaga() = default;
    ~TestClearingSaga() = default;

    /*
     * Get the record of a new transfer of 2500 cents from shard 0 to shard 1 in the given state.
     */
    [[nodiscard]] static ClearingSaga::SagaRecord getRecord(
        const ClearingSaga::SagaStateType sagaStateType)
    {
        // fill every field with a value of its own, so a round trip shows a field that gets lost
        static constexpr uint64_t sagaId = 7;
        static constexpr size_t holdKeyFirstByte = 0x10;
        static constexpr size_t requestKeyFirstByte = 0x40;
        static constexpr size_t fingerprintFirstByte = 0x80;
        static constexpr int64_t amount = 2500;
        ClearingSaga::SagaRecord sagaRecord;
        sagaRecord.sagaId = sagaId;
        for (size_t index = 0; index < LedgerDefinitions::HOLD_KEY_SIZE; ++index) {
            sagaRecord.holdKey.push_back(static_cast<uint8_t>(holdKeyFirstByte + index));
        }
        for (size_t index = 0; index < LedgerDefinitions::REQUEST_KEY_SIZE; ++index) {
            sagaRecord.requestKey.push_back(static_cast<uint8_t>(requestKeyFirstByte + index));
        }
        for (size_t index = 0; index < LedgerDefinitions::HASH_SIZE; ++index) {
            sagaRecord.fingerprint.push_back(static_cast<uint8_t>(fingerprintFirstByte + index));
        }
        sagaRecord.scope = "alice-key";
        sagaRecord.ownerName = "alice";
        sagaRecord.fromAccountName = "alice-main";
        sagaRecord.fromShardIndex = 0;
        sagaRecord.toAccountName = "carol-main";
        sagaRecord.toShardIndex = 1;
        sagaRecord.amount = Money::Money(amount, "EUR");
        sagaRecord.sagaStateType = sagaStateType;
        sagaRecord.balance = Money::Money(0, "EUR");
        sagaRecord.wallTime = 1000ms;
        return sagaRecord;
    }

    /*
     * Get the record of a new saga that waits for its hold.
     */
    [[nodiscard]] static ClearingSaga::SagaRecord getStartedRecord()
    {
        // expose the record
        return getRecord(ClearingSaga::SagaStateType::STARTED);
    }

    /*
     * Give the saga an accepted answer of the step that it waits for.
     */
    [[nodiscard]] static bool accept(ClearingSaga::ClearingSaga &clearingSaga)
    {
        // the settle step answers with its entry and the balance of the source
        static constexpr int64_t balanceAmount = 7500;
        static constexpr uint64_t entryId = 42;
        return clearingSaga.onReceivedStepResult(clearingSaga.getNextStepType(),
                                                 LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                 entryId,
                                                 Money::Money(balanceAmount, "EUR"),
                                                 2000ms);
    }

    /*
     * Give the saga a refusal of the step that it waits for.
     */
    [[nodiscard]] static bool refuse(ClearingSaga::ClearingSaga &clearingSaga,
                                     const LedgerDefinitions::LedgerStatusType ledgerStatusType)
    {
        // a refusal carries no entry and no balance
        return clearingSaga.onReceivedStepResult(clearingSaga.getNextStepType(),
                                                 ledgerStatusType,
                                                 0,
                                                 Money::Money(),
                                                 3000ms);
    }

    /*
     * Get the transient statuses that keep a saga in its state.
     */
    [[nodiscard]] static std::vector<LedgerDefinitions::LedgerStatusType> getTransientStatuses()
    {
        // BUSY, STORAGE_FULL, STORAGE_FAILED and OUTCOME_UNKNOWN
        return {LedgerDefinitions::LedgerStatusType::BUSY,
                LedgerDefinitions::LedgerStatusType::STORAGE_FULL,
                LedgerDefinitions::LedgerStatusType::STORAGE_FAILED,
                LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN};
    }

    // delete copy and move operators
    TestClearingSaga(const TestClearingSaga &other) = delete;
    TestClearingSaga &operator=(const TestClearingSaga &other) = delete;
    TestClearingSaga(TestClearingSaga &&other) noexcept = delete;
    TestClearingSaga &operator=(TestClearingSaga &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestClearingSaga,
                 "Saga states and steps convert to text",
                 "[ClearingSaga][testConverters]")
{
    // every state has a name that converts back
    static const std::vector<ClearingSaga::SagaStateType> sagaStateTypes
        = {ClearingSaga::SagaStateType::STARTED,
           ClearingSaga::SagaStateType::HELD,
           ClearingSaga::SagaStateType::CREDITED,
           ClearingSaga::SagaStateType::SETTLED,
           ClearingSaga::SagaStateType::REVERSING,
           ClearingSaga::SagaStateType::REVERSED,
           ClearingSaga::SagaStateType::FAILED};
    std::for_each(sagaStateTypes.cbegin(),
                  sagaStateTypes.cend(),
                  [](const ClearingSaga::SagaStateType sagaStateType) {
                      const std::string_view text = ClearingSaga::fromSagaStateType(sagaStateType);
                      CAPTURE(text);
                      REQUIRE(ClearingSaga::toSagaStateType(text) == sagaStateType);
                  });
    REQUIRE(ClearingSaga::fromSagaStateType(ClearingSaga::SagaStateType::SETTLED) == "settled");
    REQUIRE(ClearingSaga::fromSagaStateType(ClearingSaga::SagaStateType::UNKNOWN) == "unknown");
    REQUIRE(ClearingSaga::toSagaStateType("settled-ish") == ClearingSaga::SagaStateType::UNKNOWN);
    REQUIRE(ClearingSaga::toSagaStateType(std::string_view())
            == ClearingSaga::SagaStateType::UNKNOWN);

    // every step has a name that converts back
    static const std::vector<ClearingSaga::SagaStepType> sagaStepTypes
        = {ClearingSaga::SagaStepType::NONE,
           ClearingSaga::SagaStepType::HOLD,
           ClearingSaga::SagaStepType::CREDIT,
           ClearingSaga::SagaStepType::SETTLE,
           ClearingSaga::SagaStepType::REVERSE};
    std::for_each(sagaStepTypes.cbegin(),
                  sagaStepTypes.cend(),
                  [](const ClearingSaga::SagaStepType sagaStepType) {
                      const std::string_view text = ClearingSaga::fromSagaStepType(sagaStepType);
                      CAPTURE(text);
                      REQUIRE(ClearingSaga::toSagaStepType(text) == sagaStepType);
                  });
    REQUIRE(ClearingSaga::fromSagaStepType(ClearingSaga::SagaStepType::UNKNOWN) == "unknown");
    REQUIRE(ClearingSaga::toSagaStepType("pay") == ClearingSaga::SagaStepType::UNKNOWN);
}

TEST_CASE_METHOD(TestClearingSaga, "A saga walks the settle path", "[ClearingSaga][testSettlePath]")
{
    // a new saga waits for its hold
    ClearingSaga::ClearingSaga clearingSaga(getStartedRecord());
    REQUIRE(clearingSaga.getNextStepType() == ClearingSaga::SagaStepType::HOLD);
    REQUIRE_FALSE(clearingSaga.getEnded());

    // the hold moves it to HELD and the credit is next
    REQUIRE(accept(clearingSaga));
    REQUIRE(clearingSaga.getSagaRecord().sagaStateType == ClearingSaga::SagaStateType::HELD);
    REQUIRE(clearingSaga.getNextStepType() == ClearingSaga::SagaStepType::CREDIT);
    REQUIRE_FALSE(clearingSaga.getEnded());

    // the credit moves it to CREDITED and the settlement is next
    REQUIRE(accept(clearingSaga));
    REQUIRE(clearingSaga.getSagaRecord().sagaStateType == ClearingSaga::SagaStateType::CREDITED);
    REQUIRE(clearingSaga.getNextStepType() == ClearingSaga::SagaStepType::SETTLE);
    REQUIRE_FALSE(clearingSaga.getEnded());

    // the settlement ends it with ACCEPTED, the entry and the balance
    REQUIRE(accept(clearingSaga));
    const ClearingSaga::SagaRecord &sagaRecord = clearingSaga.getSagaRecord();
    static constexpr uint64_t entryId = 42;
    static constexpr int64_t balanceAmount = 7500;
    REQUIRE(sagaRecord.sagaStateType == ClearingSaga::SagaStateType::SETTLED);
    REQUIRE(sagaRecord.ledgerStatusType == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(sagaRecord.entryId == entryId);
    REQUIRE(sagaRecord.balance.getAmount() == balanceAmount);
    REQUIRE(sagaRecord.wallTime == 2000ms);
    REQUIRE(clearingSaga.getNextStepType() == ClearingSaga::SagaStepType::NONE);
    REQUIRE(clearingSaga.getEnded());

    // an ended saga takes no answer any more
    REQUIRE_FALSE(accept(clearingSaga));
    REQUIRE(clearingSaga.getSagaRecord().sagaStateType == ClearingSaga::SagaStateType::SETTLED);
}

TEST_CASE_METHOD(TestClearingSaga,
                 "A refused hold fails the saga with its status",
                 "[ClearingSaga][testHoldRefused]")
{
    // the hold of an account without funds is refused for good
    ClearingSaga::ClearingSaga clearingSaga(getStartedRecord());
    REQUIRE(refuse(clearingSaga, LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS));

    // the saga ended without a credit, the client gets the refusal of the hold
    const ClearingSaga::SagaRecord &sagaRecord = clearingSaga.getSagaRecord();
    REQUIRE(sagaRecord.sagaStateType == ClearingSaga::SagaStateType::FAILED);
    REQUIRE(sagaRecord.ledgerStatusType == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);
    REQUIRE(sagaRecord.entryId == uint64_t{0});
    REQUIRE(sagaRecord.balance.getAmount() == 0);
    REQUIRE(sagaRecord.balance.getCurrencyCode() == "EUR");
    REQUIRE(clearingSaga.getNextStepType() == ClearingSaga::SagaStepType::NONE);
    REQUIRE(clearingSaga.getEnded());
}

TEST_CASE_METHOD(TestClearingSaga,
                 "Every refusal of a hold fails the saga",
                 "[ClearingSaga][testHoldRefusals]")
{
    // account, owner, currency and amount problems all end the saga
    static const std::vector<LedgerDefinitions::LedgerStatusType> refusals
        = {LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT,
           LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED,
           LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH,
           LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT,
           LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST,
           LedgerDefinitions::LedgerStatusType::STALE_REQUEST,
           LedgerDefinitions::LedgerStatusType::WRONG_SHARD};
    std::for_each(refusals.cbegin(),
                  refusals.cend(),
                  [](const LedgerDefinitions::LedgerStatusType ledgerStatusType) {
                      ClearingSaga::ClearingSaga clearingSaga(getStartedRecord());
                      CAPTURE(LedgerDefinitions::getLedgerStatusTypeText(ledgerStatusType));
                      REQUIRE(refuse(clearingSaga, ledgerStatusType));
                      REQUIRE(clearingSaga.getSagaRecord().sagaStateType
                              == ClearingSaga::SagaStateType::FAILED);
                      REQUIRE(clearingSaga.getSagaRecord().ledgerStatusType == ledgerStatusType);
                      REQUIRE(clearingSaga.getEnded());
                  });
}

TEST_CASE_METHOD(TestClearingSaga,
                 "A refused credit reverses the hold and keeps its refusal",
                 "[ClearingSaga][testReverse]")
{
    // the hold is accepted, the credit to an unknown target is refused
    ClearingSaga::ClearingSaga clearingSaga(getStartedRecord());
    REQUIRE(accept(clearingSaga));
    REQUIRE(refuse(clearingSaga, LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT));

    // the saga releases the hold and is not ended yet, the refusal waits in the record
    const ClearingSaga::SagaRecord &reversingRecord = clearingSaga.getSagaRecord();
    REQUIRE(reversingRecord.sagaStateType == ClearingSaga::SagaStateType::REVERSING);
    REQUIRE(reversingRecord.ledgerStatusType
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(clearingSaga.getNextStepType() == ClearingSaga::SagaStepType::REVERSE);
    REQUIRE_FALSE(clearingSaga.getEnded());

    // the reversal ends the saga with the refusal of the credit
    REQUIRE(accept(clearingSaga));
    const ClearingSaga::SagaRecord &reversedRecord = clearingSaga.getSagaRecord();
    REQUIRE(reversedRecord.sagaStateType == ClearingSaga::SagaStateType::REVERSED);
    REQUIRE(reversedRecord.ledgerStatusType == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(reversedRecord.entryId == uint64_t{0});
    REQUIRE(reversedRecord.balance.getAmount() == 0);
    REQUIRE(clearingSaga.getEnded());
}

TEST_CASE_METHOD(TestClearingSaga,
                 "A transient answer keeps the state of every step",
                 "[ClearingSaga][testTransient]")
{
    // the saga of every state that waits for a step stays where it is
    static const std::vector<ClearingSaga::SagaStateType> sagaStateTypes
        = {ClearingSaga::SagaStateType::STARTED,
           ClearingSaga::SagaStateType::HELD,
           ClearingSaga::SagaStateType::CREDITED,
           ClearingSaga::SagaStateType::REVERSING};
    std::for_each(
        sagaStateTypes.cbegin(),
        sagaStateTypes.cend(),
        [](const ClearingSaga::SagaStateType sagaStateType) {
            std::vector<LedgerDefinitions::LedgerStatusType> statuses = getTransientStatuses();
            std::for_each(statuses.cbegin(),
                          statuses.cend(),
                          [sagaStateType](
                              const LedgerDefinitions::LedgerStatusType ledgerStatusType) {
                              ClearingSaga::ClearingSaga clearingSaga(getRecord(sagaStateType));
                              const ClearingSaga::SagaStepType nextStepType
                                  = clearingSaga.getNextStepType();
                              CAPTURE(LedgerDefinitions::getLedgerStatusTypeText(ledgerStatusType));
                              REQUIRE_FALSE(refuse(clearingSaga, ledgerStatusType));
                              REQUIRE(clearingSaga.getSagaRecord().sagaStateType == sagaStateType);
                              REQUIRE(clearingSaga.getNextStepType() == nextStepType);
                              REQUIRE_FALSE(clearingSaga.getEnded());
                          });
        });
}

TEST_CASE_METHOD(TestClearingSaga,
                 "An answer to another step is ignored",
                 "[ClearingSaga][testIgnoredAnswer]")
{
    // a credit answer must not move a saga that waits for its hold, money would appear
    ClearingSaga::ClearingSaga clearingSaga(getStartedRecord());
    REQUIRE_FALSE(clearingSaga.onReceivedStepResult(ClearingSaga::SagaStepType::CREDIT,
                                                    LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                    1,
                                                    Money::Money(1, "EUR"),
                                                    2000ms));
    REQUIRE_FALSE(clearingSaga.onReceivedStepResult(ClearingSaga::SagaStepType::SETTLE,
                                                    LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                    1,
                                                    Money::Money(1, "EUR"),
                                                    2000ms));
    REQUIRE(clearingSaga.getSagaRecord().sagaStateType == ClearingSaga::SagaStateType::STARTED);

    // a late hold answer does not move a held saga on to settled
    REQUIRE(accept(clearingSaga));
    REQUIRE_FALSE(
        clearingSaga.onReceivedStepResult(ClearingSaga::SagaStepType::HOLD,
                                          LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS,
                                          0,
                                          Money::Money(),
                                          2000ms));
    REQUIRE_FALSE(clearingSaga.onReceivedStepResult(ClearingSaga::SagaStepType::REVERSE,
                                                    LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                    0,
                                                    Money::Money(),
                                                    2000ms));
    REQUIRE(clearingSaga.getSagaRecord().sagaStateType == ClearingSaga::SagaStateType::HELD);

    // the steps none and unknown are never answers
    REQUIRE_FALSE(clearingSaga.onReceivedStepResult(ClearingSaga::SagaStepType::NONE,
                                                    LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                    0,
                                                    Money::Money(),
                                                    2000ms));
    REQUIRE_FALSE(clearingSaga.onReceivedStepResult(ClearingSaga::SagaStepType::UNKNOWN,
                                                    LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                    0,
                                                    Money::Money(),
                                                    2000ms));
    REQUIRE(clearingSaga.getSagaRecord().sagaStateType == ClearingSaga::SagaStateType::HELD);
}

TEST_CASE_METHOD(TestClearingSaga,
                 "A refused settlement is a stuck saga that is never reversed",
                 "[ClearingSaga][testStuckSettle]")
{
    // the credit stands, so the money of the hold must reach the clearing account
    ClearingSaga::ClearingSaga clearingSaga(getRecord(ClearingSaga::SagaStateType::CREDITED));
    static const std::vector<LedgerDefinitions::LedgerStatusType> refusals
        = {LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND,
           LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED,
           LedgerDefinitions::LedgerStatusType::INVALID_REQUEST};
    std::for_each(refusals.cbegin(),
                  refusals.cend(),
                  [&clearingSaga](const LedgerDefinitions::LedgerStatusType ledgerStatusType) {
                      CAPTURE(LedgerDefinitions::getLedgerStatusTypeText(ledgerStatusType));
                      REQUIRE_FALSE(refuse(clearingSaga, ledgerStatusType));
                      REQUIRE(clearingSaga.getSagaRecord().sagaStateType
                              == ClearingSaga::SagaStateType::CREDITED);
                      REQUIRE(clearingSaga.getNextStepType() == ClearingSaga::SagaStepType::SETTLE);
                      REQUIRE_FALSE(clearingSaga.getEnded());
                  });

    // the settlement that is accepted later still ends the saga
    REQUIRE(accept(clearingSaga));
    REQUIRE(clearingSaga.getSagaRecord().sagaStateType == ClearingSaga::SagaStateType::SETTLED);
}

TEST_CASE_METHOD(TestClearingSaga,
                 "A refused reversal is a stuck saga that stays reversing",
                 "[ClearingSaga][testStuckReverse]")
{
    // the hold stays until the reversal is accepted
    ClearingSaga::ClearingSaga clearingSaga(getRecord(ClearingSaga::SagaStateType::REVERSING));
    REQUIRE_FALSE(refuse(clearingSaga, LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND));
    REQUIRE(clearingSaga.getSagaRecord().sagaStateType == ClearingSaga::SagaStateType::REVERSING);
    REQUIRE(clearingSaga.getNextStepType() == ClearingSaga::SagaStepType::REVERSE);
    REQUIRE_FALSE(clearingSaga.getEnded());
    REQUIRE(accept(clearingSaga));
    REQUIRE(clearingSaga.getSagaRecord().sagaStateType == ClearingSaga::SagaStateType::REVERSED);
}

TEST_CASE_METHOD(TestClearingSaga,
                 "A saga from an unknown state does nothing",
                 "[ClearingSaga][testUnknownState]")
{
    // a record of an unknown state has no step and takes no answer
    ClearingSaga::ClearingSaga clearingSaga(getRecord(ClearingSaga::SagaStateType::UNKNOWN));
    REQUIRE(clearingSaga.getNextStepType() == ClearingSaga::SagaStepType::UNKNOWN);
    REQUIRE_FALSE(accept(clearingSaga));
    REQUIRE_FALSE(clearingSaga.getEnded());
}

TEST_CASE_METHOD(TestClearingSaga,
                 "Every ended state has no next step",
                 "[ClearingSaga][testEndedStates]")
{
    // settled, reversed and failed are the three ends
    static const std::vector<ClearingSaga::SagaStateType> sagaStateTypes
        = {ClearingSaga::SagaStateType::SETTLED,
           ClearingSaga::SagaStateType::REVERSED,
           ClearingSaga::SagaStateType::FAILED};
    std::for_each(sagaStateTypes.cbegin(),
                  sagaStateTypes.cend(),
                  [](const ClearingSaga::SagaStateType sagaStateType) {
                      const ClearingSaga::ClearingSaga clearingSaga(getRecord(sagaStateType));
                      REQUIRE(clearingSaga.getNextStepType() == ClearingSaga::SagaStepType::NONE);
                      REQUIRE(clearingSaga.getEnded());
                  });
}

TEST_CASE_METHOD(TestClearingSaga,
                 "Attempts count the sends of a step and start again with a new state",
                 "[ClearingSaga][testAttempts]")
{
    // every send of the step is an attempt
    ClearingSaga::ClearingSaga clearingSaga(getStartedRecord());
    REQUIRE(clearingSaga.getAttemptCount() == uint64_t{0});
    REQUIRE(clearingSaga.onSentStep() == uint64_t{1});
    REQUIRE(clearingSaga.onSentStep() == uint64_t{2});
    REQUIRE(clearingSaga.getAttemptCount() == uint64_t{2});

    // a transient answer keeps the attempts, the step is sent again
    REQUIRE_FALSE(refuse(clearingSaga, LedgerDefinitions::LedgerStatusType::BUSY));
    REQUIRE(clearingSaga.getAttemptCount() == uint64_t{2});

    // a new state starts with no attempts
    REQUIRE(accept(clearingSaga));
    REQUIRE(clearingSaga.getAttemptCount() == uint64_t{0});
    REQUIRE(clearingSaga.onSentStep() == uint64_t{1});
}

TEST_CASE_METHOD(TestClearingSaga,
                 "Step request keys are deterministic and differ per step",
                 "[ClearingSaga][testStepRequestKey]")
{
    // the key of a step is the same after a restart, so a resend is applied once
    const ClearingSaga::SagaRecord sagaRecord = getStartedRecord();
    const std::vector<uint8_t> holdKey = getStartedRecord().holdKey;
    const std::vector<uint8_t> firstKey
        = ClearingSaga::getStepRequestKey(sagaRecord.holdKey, ClearingSaga::SagaStepType::HOLD);
    const std::vector<uint8_t> secondKey
        = ClearingSaga::getStepRequestKey(holdKey, ClearingSaga::SagaStepType::HOLD);
    REQUIRE(firstKey.size() == LedgerDefinitions::REQUEST_KEY_SIZE);
    REQUIRE(firstKey == secondKey);

    // every step has a key of its own
    static const std::vector<ClearingSaga::SagaStepType> sagaStepTypes
        = {ClearingSaga::SagaStepType::HOLD,
           ClearingSaga::SagaStepType::CREDIT,
           ClearingSaga::SagaStepType::SETTLE,
           ClearingSaga::SagaStepType::REVERSE};
    std::vector<std::vector<uint8_t>> keys;
    std::for_each(sagaStepTypes.cbegin(),
                  sagaStepTypes.cend(),
                  [&holdKey, &keys](const ClearingSaga::SagaStepType sagaStepType) {
                      keys.push_back(ClearingSaga::getStepRequestKey(holdKey, sagaStepType));
                  });
    std::sort(keys.begin(), keys.end());
    REQUIRE(std::adjacent_find(keys.cbegin(), keys.cend()) == keys.cend());

    // another hold key gives another key
    std::vector<uint8_t> otherHoldKey = holdKey;
    otherHoldKey.front() = static_cast<uint8_t>(otherHoldKey.front() + 1);
    REQUIRE_FALSE(ClearingSaga::getStepRequestKey(otherHoldKey, ClearingSaga::SagaStepType::HOLD)
                  == firstKey);

    // the key never equals the hold key, which the client could not forge
    REQUIRE_FALSE(firstKey == holdKey);
}

TEST_CASE_METHOD(TestClearingSaga,
                 "A saga record round trips in every state",
                 "[ClearingSaga][testRecordRoundTrip]")
{
    // the states of the list all keep every field
    static const std::vector<ClearingSaga::SagaStateType> sagaStateTypes
        = {ClearingSaga::SagaStateType::STARTED,
           ClearingSaga::SagaStateType::HELD,
           ClearingSaga::SagaStateType::CREDITED,
           ClearingSaga::SagaStateType::SETTLED,
           ClearingSaga::SagaStateType::REVERSING,
           ClearingSaga::SagaStateType::REVERSED,
           ClearingSaga::SagaStateType::FAILED};
    std::for_each(sagaStateTypes.cbegin(),
                  sagaStateTypes.cend(),
                  [](const ClearingSaga::SagaStateType sagaStateType) {
                      static constexpr uint64_t entryId = 123456789012;
                      static constexpr int64_t balanceAmount = -5;
                      ClearingSaga::SagaRecord sagaRecord = getRecord(sagaStateType);
                      sagaRecord.ledgerStatusType
                          = LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT;
                      sagaRecord.entryId = entryId;
                      sagaRecord.balance = Money::Money(balanceAmount, "EUR");
                      const std::vector<uint8_t> bytes = ClearingSaga::getSagaRecordBytes(
                          sagaRecord);
                      REQUIRE_FALSE(bytes.empty());
                      ClearingSaga::SagaRecord readRecord;
                      REQUIRE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size(), readRecord));
                      REQUIRE(readRecord.sagaId == sagaRecord.sagaId);
                      REQUIRE(readRecord.holdKey == sagaRecord.holdKey);
                      REQUIRE(readRecord.scope == sagaRecord.scope);
                      REQUIRE(readRecord.requestKey == sagaRecord.requestKey);
                      REQUIRE(readRecord.fingerprint == sagaRecord.fingerprint);
                      REQUIRE(readRecord.ownerName == sagaRecord.ownerName);
                      REQUIRE(readRecord.fromAccountName == sagaRecord.fromAccountName);
                      REQUIRE(readRecord.fromShardIndex == sagaRecord.fromShardIndex);
                      REQUIRE(readRecord.toAccountName == sagaRecord.toAccountName);
                      REQUIRE(readRecord.toShardIndex == sagaRecord.toShardIndex);
                      REQUIRE(readRecord.amount.getEqual(sagaRecord.amount));
                      REQUIRE(readRecord.sagaStateType == sagaRecord.sagaStateType);
                      REQUIRE(readRecord.ledgerStatusType == sagaRecord.ledgerStatusType);
                      REQUIRE(readRecord.entryId == sagaRecord.entryId);
                      REQUIRE(readRecord.balance.getEqual(sagaRecord.balance));
                      REQUIRE(readRecord.wallTime == sagaRecord.wallTime);

                      // the bytes of the record read are the bytes that were written
                      REQUIRE(ClearingSaga::getSagaRecordBytes(readRecord) == bytes);
                  });
}

TEST_CASE_METHOD(TestClearingSaga,
                 "A saga record of an insecure service has an empty owner",
                 "[ClearingSaga][testInsecureRecord]")
{
    // the lab mode has no session, so no owner
    ClearingSaga::SagaRecord sagaRecord = getStartedRecord();
    sagaRecord.ownerName.clear();
    sagaRecord.scope = std::string(LedgerDefinitions::INSECURE_SCOPE);
    const std::vector<uint8_t> bytes = ClearingSaga::getSagaRecordBytes(sagaRecord);
    ClearingSaga::SagaRecord readRecord;
    REQUIRE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size(), readRecord));
    REQUIRE(readRecord.ownerName.empty());
    REQUIRE(readRecord.scope == LedgerDefinitions::INSECURE_SCOPE);
}

TEST_CASE_METHOD(TestClearingSaga,
                 "A saga record that is not strict is refused",
                 "[ClearingSaga][testRecordRefused]")
{
    // the bytes of a good record
    const ClearingSaga::SagaRecord sagaRecord = getRecord(ClearingSaga::SagaStateType::HELD);
    const std::vector<uint8_t> bytes = ClearingSaga::getSagaRecordBytes(sagaRecord);
    ClearingSaga::SagaRecord readRecord;
    REQUIRE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size(), readRecord));

    // nothing and a part of the record are no record
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(bytes.data(), 0, readRecord));
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size() - 1, readRecord));
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size() / 2, readRecord));

    // bytes after the record are refused
    std::vector<uint8_t> trailingBytes = bytes;
    trailingBytes.push_back(0);
    REQUIRE_FALSE(
        ClearingSaga::readSagaRecord(trailingBytes.data(), trailingBytes.size(), readRecord));

    // an array of 17 elements is not the record of 16, however well formed
    static constexpr size_t countLowByteIndex = 2;
    static constexpr uint8_t nilByte = 0xC0;
    std::vector<uint8_t> longerBytes = bytes;
    REQUIRE(longerBytes.at(countLowByteIndex) == 0x10);
    longerBytes.at(countLowByteIndex) = 0x11;
    longerBytes.push_back(nilByte);
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(longerBytes.data(), longerBytes.size(), readRecord));

    // an array of 15 elements misses a field
    std::vector<uint8_t> shorterBytes = bytes;
    shorterBytes.at(countLowByteIndex) = 0x0F;
    shorterBytes.pop_back();
    REQUIRE_FALSE(
        ClearingSaga::readSagaRecord(shorterBytes.data(), shorterBytes.size(), readRecord));

    // a map or a number is no record
    static const std::vector<uint8_t> numberBytes = {0x01};
    static const std::vector<uint8_t> mapBytes = {0x80};
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(numberBytes.data(), numberBytes.size(), readRecord));
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(mapBytes.data(), mapBytes.size(), readRecord));
}

TEST_CASE_METHOD(TestClearingSaga,
                 "A saga record with a field out of range is refused",
                 "[ClearingSaga][testRecordFields]")
{
    // every record of the list breaks one rule of the log
    ClearingSaga::SagaRecord readRecord;
    ClearingSaga::SagaRecord sagaRecord = getRecord(ClearingSaga::SagaStateType::HELD);
    sagaRecord.holdKey.pop_back();
    std::vector<uint8_t> bytes = ClearingSaga::getSagaRecordBytes(sagaRecord);
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size(), readRecord));

    // a request key of the wrong size
    sagaRecord = getRecord(ClearingSaga::SagaStateType::HELD);
    sagaRecord.requestKey.push_back(0);
    bytes = ClearingSaga::getSagaRecordBytes(sagaRecord);
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size(), readRecord));

    // a fingerprint of the wrong size
    sagaRecord = getRecord(ClearingSaga::SagaStateType::HELD);
    sagaRecord.fingerprint.clear();
    bytes = ClearingSaga::getSagaRecordBytes(sagaRecord);
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size(), readRecord));

    // a state that is no state
    sagaRecord = getRecord(ClearingSaga::SagaStateType::UNKNOWN);
    bytes = ClearingSaga::getSagaRecordBytes(sagaRecord);
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size(), readRecord));

    // a status that is no status
    sagaRecord = getRecord(ClearingSaga::SagaStateType::FAILED);
    sagaRecord.ledgerStatusType = static_cast<LedgerDefinitions::LedgerStatusType>(200);
    bytes = ClearingSaga::getSagaRecordBytes(sagaRecord);
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size(), readRecord));

    // a shard that the port table does not have
    sagaRecord = getRecord(ClearingSaga::SagaStateType::HELD);
    sagaRecord.toShardIndex = LedgerSettings::MAXIMUM_SHARD_COUNT;
    bytes = ClearingSaga::getSagaRecordBytes(sagaRecord);
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size(), readRecord));

    // an account name that is empty or longer than the limit
    sagaRecord = getRecord(ClearingSaga::SagaStateType::HELD);
    sagaRecord.fromAccountName.clear();
    bytes = ClearingSaga::getSagaRecordBytes(sagaRecord);
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size(), readRecord));
    sagaRecord = getRecord(ClearingSaga::SagaStateType::HELD);
    sagaRecord.toAccountName = std::string(LedgerSettings::MAXIMUM_ACCOUNT_NAME_LENGTH + 1, 'a');
    bytes = ClearingSaga::getSagaRecordBytes(sagaRecord);
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size(), readRecord));

    // an owner name longer than the limit
    sagaRecord = getRecord(ClearingSaga::SagaStateType::HELD);
    sagaRecord.ownerName = std::string(LedgerSettings::MAXIMUM_USER_NAME_LENGTH + 1, 'a');
    bytes = ClearingSaga::getSagaRecordBytes(sagaRecord);
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size(), readRecord));

    // an amount without a currency of the table
    sagaRecord = getRecord(ClearingSaga::SagaStateType::HELD);
    sagaRecord.amount = Money::Money(1, "XXX");
    bytes = ClearingSaga::getSagaRecordBytes(sagaRecord);
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size(), readRecord));

    // the longest names of the limits are still records
    sagaRecord = getRecord(ClearingSaga::SagaStateType::HELD);
    sagaRecord.fromAccountName = std::string(LedgerSettings::MAXIMUM_ACCOUNT_NAME_LENGTH, 'a');
    sagaRecord.ownerName = std::string(LedgerSettings::MAXIMUM_USER_NAME_LENGTH, 'b');
    bytes = ClearingSaga::getSagaRecordBytes(sagaRecord);
    REQUIRE(ClearingSaga::readSagaRecord(bytes.data(), bytes.size(), readRecord));
    REQUIRE(readRecord.fromAccountName == sagaRecord.fromAccountName);
}

TEST_CASE_METHOD(TestClearingSaga,
                 "A refused record keeps the output untouched",
                 "[ClearingSaga][testRecordOutput]")
{
    // a record that fails to read leaves the earlier content alone
    ClearingSaga::SagaRecord readRecord = getRecord(ClearingSaga::SagaStateType::CREDITED);
    static const std::vector<uint8_t> garbage = {0xFF, 0xFF, 0xFF};
    REQUIRE_FALSE(ClearingSaga::readSagaRecord(garbage.data(), garbage.size(), readRecord));
    REQUIRE(readRecord.sagaStateType == ClearingSaga::SagaStateType::CREDITED);
    REQUIRE(readRecord.fromAccountName == "alice-main");
}
