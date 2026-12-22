#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <random>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/arena/include/InputQueue.h"

using namespace netcom;
using namespace std::chrono_literals;

class TestInputQueue
{
public:
    /*
     * Input queue test fixture.
     */
    TestInputQueue()
        : inputQueue(nullptr)
    {
        // initialize input queue with a capacity of four and the windows of the arena
        this->inputQueue.reset(new InputQueue::InputQueue(4,
                                                          ArenaSettings::MAXIMUM_INPUT_LEAD_TICKS,
                                                          ArenaSettings::MAXIMUM_INPUT_LAG_TICKS));
    }
    ~TestInputQueue()
    {
        // close input queue
        this->inputQueue.reset(nullptr);
    }

    /*
     * Get an input of a sequence for a tick with the flags.
     */
    [[nodiscard]] static InputQueue::QueuedInput getInput(const uint64_t sequence,
                                                          const uint64_t tick,
                                                          const uint8_t inputFlags)
    {
        // fill the fields
        InputQueue::QueuedInput queuedInput;
        queuedInput.sequence = sequence;
        queuedInput.tick = tick;
        queuedInput.inputFlags = inputFlags;
        return queuedInput;
    }

    // delete copy and move operators
    TestInputQueue(const TestInputQueue &other) = delete;
    TestInputQueue &operator=(const TestInputQueue &other) = delete;
    TestInputQueue(TestInputQueue &&other) noexcept = delete;
    TestInputQueue &operator=(TestInputQueue &&other) noexcept = delete;

protected:
    std::unique_ptr<InputQueue::InputQueue> inputQueue; // input queue under test
};

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue is empty and has counted nothing at first",
                 "[InputQueue][testInitialState]")
{
    // check the counters
    REQUIRE(inputQueue->getSize() == static_cast<size_t>(0));
    REQUIRE(inputQueue->getAcceptedSequence() == static_cast<uint64_t>(0));
    REQUIRE(inputQueue->getAppliedSequence() == static_cast<uint64_t>(0));
    REQUIRE(inputQueue->getRefusedCount() == static_cast<uint64_t>(0));
    REQUIRE(inputQueue->getMovedCount() == static_cast<uint64_t>(0));

    // nothing to take
    InputQueue::QueuedInput queuedInput;
    REQUIRE_FALSE(inputQueue->pop(100, queuedInput));
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue accepts an input of the current tick and hands it out once",
                 "[InputQueue][testAccepted]")
{
    // input for the current tick
    REQUIRE(inputQueue->push(100, getInput(1, 100, ArenaDefinitions::INPUT_UP))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    REQUIRE(inputQueue->getSize() == static_cast<size_t>(1));
    REQUIRE(inputQueue->getAcceptedSequence() == static_cast<uint64_t>(1));
    REQUIRE(inputQueue->getRefusedCount() == static_cast<uint64_t>(0));

    // pop takes it with all its fields and sets the applied sequence
    InputQueue::QueuedInput queuedInput;
    REQUIRE(inputQueue->pop(100, queuedInput));
    REQUIRE(queuedInput.sequence == static_cast<uint64_t>(1));
    REQUIRE(queuedInput.tick == static_cast<uint64_t>(100));
    REQUIRE(queuedInput.inputFlags == ArenaDefinitions::INPUT_UP);
    REQUIRE(inputQueue->getAppliedSequence() == static_cast<uint64_t>(1));
    REQUIRE(inputQueue->getSize() == static_cast<size_t>(0));

    // a second pop of the tick finds nothing
    REQUIRE_FALSE(inputQueue->pop(100, queuedInput));
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue refuses every flag that is not defined",
                 "[InputQueue][testInvalidFlags]")
{
    // undefined bits one by one and all of them
    static const std::array<uint8_t, 5> invalidFlags = {0x20, 0x40, 0x80, 0xFF, 0x30};
    std::for_each(invalidFlags.cbegin(), invalidFlags.cend(), [this](const uint8_t inputFlags) {
        CAPTURE(inputFlags);
        REQUIRE(inputQueue->push(100, getInput(1, 100, inputFlags))
                == ArenaDefinitions::InputVerdictType::INVALID_FLAGS);
    });
    REQUIRE(inputQueue->getRefusedCount() == static_cast<uint64_t>(5));

    // a refused input leaves no trace, the sequence is still free
    REQUIRE(inputQueue->getSize() == static_cast<size_t>(0));
    REQUIRE(inputQueue->getAcceptedSequence() == static_cast<uint64_t>(0));

    // every defined combination is fine
    REQUIRE(inputQueue->push(100, getInput(1, 100, ArenaDefinitions::INPUT_FLAG_MASK))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue refuses a sequence that does not rise",
                 "[InputQueue][testDuplicate]")
{
    // sequence 5 is accepted
    REQUIRE(inputQueue->push(100, getInput(5, 100, 0))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);

    // the same and lower sequences are duplicates, even for another tick
    REQUIRE(inputQueue->push(100, getInput(5, 101, 0))
            == ArenaDefinitions::InputVerdictType::DUPLICATE);
    REQUIRE(inputQueue->push(100, getInput(4, 101, 0))
            == ArenaDefinitions::InputVerdictType::DUPLICATE);
    REQUIRE(inputQueue->push(100, getInput(0, 101, 0))
            == ArenaDefinitions::InputVerdictType::DUPLICATE);
    REQUIRE(inputQueue->getRefusedCount() == static_cast<uint64_t>(3));
    REQUIRE(inputQueue->getSize() == static_cast<size_t>(1));

    // a gap in the sequence is fine, only the order counts
    REQUIRE(inputQueue->push(100, getInput(9, 101, 0))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    REQUIRE(inputQueue->getAcceptedSequence() == static_cast<uint64_t>(9));
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue refuses sequence zero on a fresh queue",
                 "[InputQueue][testSequenceZero]")
{
    // the first valid sequence is one
    REQUIRE(inputQueue->push(100, getInput(0, 100, 0))
            == ArenaDefinitions::InputVerdictType::DUPLICATE);
    REQUIRE(inputQueue->push(100, getInput(1, 100, 0))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue accepts a tick up to the lead and refuses one beyond",
                 "[InputQueue][testTooEarly]")
{
    // the lead is ten ticks
    const uint64_t currentTick = 100;
    REQUIRE(inputQueue->push(currentTick, getInput(1, 110, 0))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    REQUIRE(inputQueue->push(currentTick, getInput(2, 111, 0))
            == ArenaDefinitions::InputVerdictType::TOO_EARLY);
    REQUIRE(inputQueue->push(currentTick, getInput(3, 100000, 0))
            == ArenaDefinitions::InputVerdictType::TOO_EARLY);
    REQUIRE(inputQueue->getRefusedCount() == static_cast<uint64_t>(2));

    // the largest tick does not overflow the window
    REQUIRE(inputQueue->push(currentTick, getInput(4, std::numeric_limits<uint64_t>::max(), 0))
            == ArenaDefinitions::InputVerdictType::TOO_EARLY);

    // a refused input did not take its sequence
    REQUIRE(inputQueue->getAcceptedSequence() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue moves a late input within the lag to the current tick",
                 "[InputQueue][testMovedLate]")
{
    // the lag is four ticks, an input for tick 96 at tick 100 is moved
    REQUIRE(inputQueue->push(100, getInput(1, 96, ArenaDefinitions::INPUT_LEFT))
            == ArenaDefinitions::InputVerdictType::MOVED_LATE);
    REQUIRE(inputQueue->getMovedCount() == static_cast<uint64_t>(1));
    REQUIRE(inputQueue->getRefusedCount() == static_cast<uint64_t>(0));
    REQUIRE(inputQueue->getAcceptedSequence() == static_cast<uint64_t>(1));

    // it waits for the current tick, not for the tick it was meant for
    InputQueue::QueuedInput queuedInput;
    REQUIRE_FALSE(inputQueue->pop(96, queuedInput));
    REQUIRE(inputQueue->getSize() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue hands a moved input out at the current tick",
                 "[InputQueue][testMovedLatePop]")
{
    // moved to tick 100
    REQUIRE(inputQueue->push(100, getInput(7, 97, ArenaDefinitions::INPUT_DOWN))
            == ArenaDefinitions::InputVerdictType::MOVED_LATE);
    InputQueue::QueuedInput queuedInput;
    REQUIRE(inputQueue->pop(100, queuedInput));
    REQUIRE(queuedInput.tick == static_cast<uint64_t>(100));
    REQUIRE(queuedInput.sequence == static_cast<uint64_t>(7));
    REQUIRE(queuedInput.inputFlags == ArenaDefinitions::INPUT_DOWN);
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue refuses an input later than the lag",
                 "[InputQueue][testTooLate]")
{
    // five ticks behind is one more than the lag
    REQUIRE(inputQueue->push(100, getInput(1, 95, 0))
            == ArenaDefinitions::InputVerdictType::TOO_LATE);
    REQUIRE(inputQueue->push(100, getInput(2, 0, 0))
            == ArenaDefinitions::InputVerdictType::TOO_LATE);
    REQUIRE(inputQueue->getRefusedCount() == static_cast<uint64_t>(2));
    REQUIRE(inputQueue->getMovedCount() == static_cast<uint64_t>(0));

    // the lag never goes below tick zero
    REQUIRE(inputQueue->push(3, getInput(3, 0, 0))
            == ArenaDefinitions::InputVerdictType::MOVED_LATE);
    REQUIRE(inputQueue->push(0, getInput(4, 0, 0)) == ArenaDefinitions::InputVerdictType::ACCEPTED);
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue lets an input on time take its tick over from a moved one",
                 "[InputQueue][testMovedReplaced]")
{
    // a late input moves to tick 100, the input for tick 100 that follows it replaces it
    REQUIRE(inputQueue->push(100, getInput(1, 99, ArenaDefinitions::INPUT_LEFT))
            == ArenaDefinitions::InputVerdictType::MOVED_LATE);
    REQUIRE(inputQueue->push(100, getInput(2, 100, ArenaDefinitions::INPUT_RIGHT))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    REQUIRE(inputQueue->getRefusedCount() == static_cast<uint64_t>(0));
    REQUIRE(inputQueue->getSize() == static_cast<size_t>(1));

    // the tick holds the newer input, a third one for it is over the rate
    REQUIRE(inputQueue->push(100, getInput(3, 100, ArenaDefinitions::INPUT_UP))
            == ArenaDefinitions::InputVerdictType::OVER_RATE);
    InputQueue::QueuedInput queuedInput;
    REQUIRE(inputQueue->pop(100, queuedInput));
    REQUIRE(queuedInput.sequence == static_cast<uint64_t>(2));
    REQUIRE(queuedInput.inputFlags == ArenaDefinitions::INPUT_RIGHT);
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue takes one input per tick",
                 "[InputQueue][testOverRate]")
{
    // the second input of a tick is refused
    REQUIRE(inputQueue->push(100, getInput(1, 100, 0))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    REQUIRE(inputQueue->push(100, getInput(2, 100, ArenaDefinitions::INPUT_FIRE))
            == ArenaDefinitions::InputVerdictType::OVER_RATE);
    REQUIRE(inputQueue->getRefusedCount() == static_cast<uint64_t>(1));

    // a late input that would move onto the taken tick is too late, an overloaded room delivers such inputs in a row
    REQUIRE(inputQueue->push(100, getInput(3, 98, 0))
            == ArenaDefinitions::InputVerdictType::TOO_LATE);
    REQUIRE(inputQueue->getMovedCount() == static_cast<uint64_t>(0));

    // the sequence of a refused input stays free, it goes to another tick
    REQUIRE(inputQueue->getAcceptedSequence() == static_cast<uint64_t>(1));
    REQUIRE(inputQueue->push(100, getInput(2, 101, 0))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);

    // the first input is the one that the tick keeps
    InputQueue::QueuedInput queuedInput;
    REQUIRE(inputQueue->pop(100, queuedInput));
    REQUIRE(queuedInput.sequence == static_cast<uint64_t>(1));
    REQUIRE(queuedInput.inputFlags == 0);
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue refuses a full queue until an input is taken",
                 "[InputQueue][testQueueFull]")
{
    // capacity is four, ticks 100 to 103
    for (uint64_t index = 0; index < 4; ++index) {
        CAPTURE(index);
        REQUIRE(inputQueue->push(100, getInput(index + 1, 100 + index, 0))
                == ArenaDefinitions::InputVerdictType::ACCEPTED);
    }
    REQUIRE(inputQueue->getSize() == static_cast<size_t>(4));

    // the fifth is refused and the queue stays as it was
    REQUIRE(inputQueue->push(100, getInput(5, 104, 0))
            == ArenaDefinitions::InputVerdictType::QUEUE_FULL);
    REQUIRE(inputQueue->getRefusedCount() == static_cast<uint64_t>(1));
    REQUIRE(inputQueue->getSize() == static_cast<size_t>(4));
    REQUIRE(inputQueue->getAcceptedSequence() == static_cast<uint64_t>(4));

    // a taken input makes room for the same input again
    InputQueue::QueuedInput queuedInput;
    REQUIRE(inputQueue->pop(100, queuedInput));
    REQUIRE(inputQueue->push(101, getInput(5, 104, 0))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue checks in the documented order",
                 "[InputQueue][testCheckOrder]")
{
    // sequence 1 for tick 100 is queued
    REQUIRE(inputQueue->push(100, getInput(1, 100, 0))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);

    // flags come before the sequence
    REQUIRE(inputQueue->push(100, getInput(1, 100, 0x80))
            == ArenaDefinitions::InputVerdictType::INVALID_FLAGS);

    // the sequence comes before the window
    REQUIRE(inputQueue->push(100, getInput(1, 5000, 0))
            == ArenaDefinitions::InputVerdictType::DUPLICATE);
    REQUIRE(inputQueue->push(100, getInput(1, 1, 0))
            == ArenaDefinitions::InputVerdictType::DUPLICATE);

    // the window comes before the rate
    REQUIRE(inputQueue->push(100, getInput(2, 5000, 0))
            == ArenaDefinitions::InputVerdictType::TOO_EARLY);

    // the rate comes before the capacity
    for (uint64_t index = 1; index < 4; ++index) {
        REQUIRE(inputQueue->push(100, getInput(index + 1, 100 + index, 0))
                == ArenaDefinitions::InputVerdictType::ACCEPTED);
    }
    REQUIRE(inputQueue->push(100, getInput(5, 100, 0))
            == ArenaDefinitions::InputVerdictType::OVER_RATE);
    REQUIRE(inputQueue->push(100, getInput(5, 104, 0))
            == ArenaDefinitions::InputVerdictType::QUEUE_FULL);
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue drops older inputs when it takes the input of a tick",
                 "[InputQueue][testPopDropsOlder]")
{
    // ticks 100, 101 and 103 are queued
    REQUIRE(inputQueue->push(100, getInput(1, 100, 0))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    REQUIRE(inputQueue->push(100, getInput(2, 101, 0))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    REQUIRE(inputQueue->push(100, getInput(3, 103, 0))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);

    // tick 102 has no input and drops the older ones, the applied sequence stays
    InputQueue::QueuedInput queuedInput;
    REQUIRE_FALSE(inputQueue->pop(102, queuedInput));
    REQUIRE(inputQueue->getSize() == static_cast<size_t>(1));
    REQUIRE(inputQueue->getAppliedSequence() == static_cast<uint64_t>(0));

    // tick 103 is taken with its sequence
    REQUIRE(inputQueue->pop(103, queuedInput));
    REQUIRE(queuedInput.sequence == static_cast<uint64_t>(3));
    REQUIRE(inputQueue->getAppliedSequence() == static_cast<uint64_t>(3));
    REQUIRE(inputQueue->getSize() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue clear keeps the sequence check",
                 "[InputQueue][testClear]")
{
    // inputs 1 to 3 are queued and input 1 is applied
    REQUIRE(inputQueue->push(100, getInput(1, 100, 0))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    REQUIRE(inputQueue->push(100, getInput(2, 101, 0))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    REQUIRE(inputQueue->push(100, getInput(3, 102, 0))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    InputQueue::QueuedInput queuedInput;
    REQUIRE(inputQueue->pop(100, queuedInput));

    // clear drops the queued inputs and keeps the sequences
    inputQueue->clear();
    REQUIRE(inputQueue->getSize() == static_cast<size_t>(0));
    REQUIRE(inputQueue->getAcceptedSequence() == static_cast<uint64_t>(3));
    REQUIRE(inputQueue->getAppliedSequence() == static_cast<uint64_t>(1));

    // a resumed session can not replay its old inputs
    REQUIRE(inputQueue->push(101, getInput(2, 101, 0))
            == ArenaDefinitions::InputVerdictType::DUPLICATE);
    REQUIRE(inputQueue->push(101, getInput(3, 101, 0))
            == ArenaDefinitions::InputVerdictType::DUPLICATE);
    REQUIRE(inputQueue->push(101, getInput(4, 101, 0))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    REQUIRE_FALSE(inputQueue->pop(100, queuedInput));
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue lets a speed hack move no faster than one input per tick",
                 "[InputQueue][testSpeedHack]")
{
    // twenty inputs per tick for three ticks, each with a new sequence
    uint64_t sequence = 0;
    uint64_t acceptedCount = 0;
    for (uint64_t tick = 100; tick < 103; ++tick) {
        for (uint32_t burst = 0; burst < 20; ++burst) {
            ++sequence;
            const ArenaDefinitions::InputVerdictType inputVerdictType
                = inputQueue->push(tick, getInput(sequence, tick, ArenaDefinitions::INPUT_RIGHT));
            if (inputVerdictType == ArenaDefinitions::InputVerdictType::ACCEPTED) {
                ++acceptedCount;
            }
        }

        // the tick takes one input and the room applies one
        InputQueue::QueuedInput queuedInput;
        REQUIRE(inputQueue->pop(tick, queuedInput));
        REQUIRE_FALSE(inputQueue->pop(tick, queuedInput));
    }
    REQUIRE(acceptedCount == static_cast<uint64_t>(3));
    REQUIRE(inputQueue->getRefusedCount() == static_cast<uint64_t>(57));
}

TEST_CASE_METHOD(TestInputQueue,
                 "Input queue counts every verdict of a seeded random run",
                 "[InputQueue][testProperty]")
{
    // random inputs around the current tick
    std::mt19937 random(777);
    uint64_t refusedCount = 0;
    uint64_t movedCount = 0;
    uint64_t sequence = 0;
    uint64_t previousAccepted = 0;
    for (uint64_t currentTick = 50; currentTick < 2050; ++currentTick) {
        CAPTURE(currentTick);
        const uint32_t pushCount = random() % 4;
        for (uint32_t index = 0; index < pushCount; ++index) {
            // sequences rise most of the time, a few repeat
            if (random() % 8 != 0) {
                ++sequence;
            }
            const uint64_t inputTick = currentTick - 8 + random() % 28;
            const uint8_t inputFlags = static_cast<uint8_t>(random() % 40);
            const ArenaDefinitions::InputVerdictType inputVerdictType
                = inputQueue->push(currentTick, getInput(sequence, inputTick, inputFlags));
            if (inputVerdictType == ArenaDefinitions::InputVerdictType::MOVED_LATE) {
                ++movedCount;
            } else if (inputVerdictType != ArenaDefinitions::InputVerdictType::ACCEPTED) {
                ++refusedCount;
            }

            // the accepted sequence never falls and the queue never exceeds its capacity
            REQUIRE(inputQueue->getAcceptedSequence() >= previousAccepted);
            previousAccepted = inputQueue->getAcceptedSequence();
            REQUIRE(inputQueue->getSize() <= static_cast<size_t>(4));
        }

        // the room takes the input of the tick
        InputQueue::QueuedInput queuedInput;
        if (inputQueue->pop(currentTick, queuedInput)) {
            REQUIRE(queuedInput.tick == currentTick);
            REQUIRE(inputQueue->getAppliedSequence() == queuedInput.sequence);
        }
    }

    // the counters match the verdicts
    REQUIRE(inputQueue->getRefusedCount() == refusedCount);
    REQUIRE(inputQueue->getMovedCount() == movedCount);
    REQUIRE(movedCount > static_cast<uint64_t>(0));
    REQUIRE(refusedCount > static_cast<uint64_t>(0));
}
