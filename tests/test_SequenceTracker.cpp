#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <string_view>

#include <catch2/catch_all.hpp>

#include "../patterns/include/SequenceTracker.h"

using namespace netcom;

class TestSequenceTracker
{
public:
    /*
     * Sequence tracker test fixture.
     */
    TestSequenceTracker()
        : sequenceTracker()
        , sequenceGap()
    {}
    ~TestSequenceTracker() = default;

    /*
     * Track a sequence of the stream "topic" and get its status, the gap of a GAP stays in the fixture.
     */
    [[nodiscard]] SequenceTracker::SequenceStatusType track(const uint64_t sequence)
    {
        // expose the status
        return this->sequenceTracker.track("topic", sequence, this->sequenceGap);
    }

    // delete copy and move operators
    TestSequenceTracker(const TestSequenceTracker &other) = delete;
    TestSequenceTracker &operator=(const TestSequenceTracker &other) = delete;
    TestSequenceTracker(TestSequenceTracker &&other) noexcept = delete;
    TestSequenceTracker &operator=(TestSequenceTracker &&other) noexcept = delete;

protected:
    SequenceTracker::SequenceTracker sequenceTracker; // tracker under test
    SequenceTracker::SequenceGap sequenceGap;         // gap of the last GAP status
};

TEST_CASE_METHOD(TestSequenceTracker,
                 "Status types convert to strings and back",
                 "[SequenceTracker][testStatusConversion]")
{
    REQUIRE(SequenceTracker::fromSequenceStatusType(SequenceTracker::SequenceStatusType::UNKNOWN)
            == std::string_view("UNKNOWN"));
    REQUIRE(SequenceTracker::fromSequenceStatusType(SequenceTracker::SequenceStatusType::FIRST)
            == std::string_view("FIRST"));
    REQUIRE(SequenceTracker::fromSequenceStatusType(SequenceTracker::SequenceStatusType::IN_ORDER)
            == std::string_view("IN_ORDER"));
    REQUIRE(SequenceTracker::fromSequenceStatusType(SequenceTracker::SequenceStatusType::GAP)
            == std::string_view("GAP"));
    REQUIRE(SequenceTracker::fromSequenceStatusType(SequenceTracker::SequenceStatusType::DUPLICATE)
            == std::string_view("DUPLICATE"));
    REQUIRE(SequenceTracker::fromSequenceStatusType(SequenceTracker::SequenceStatusType::RESTARTED)
            == std::string_view("RESTARTED"));
    REQUIRE(SequenceTracker::fromSequenceStatusType(
                static_cast<SequenceTracker::SequenceStatusType>(99))
            == std::string_view("UNKNOWN"));
    REQUIRE(SequenceTracker::toSequenceStatusType("FIRST")
            == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(SequenceTracker::toSequenceStatusType("IN_ORDER")
            == SequenceTracker::SequenceStatusType::IN_ORDER);
    REQUIRE(SequenceTracker::toSequenceStatusType("GAP")
            == SequenceTracker::SequenceStatusType::GAP);
    REQUIRE(SequenceTracker::toSequenceStatusType("DUPLICATE")
            == SequenceTracker::SequenceStatusType::DUPLICATE);
    REQUIRE(SequenceTracker::toSequenceStatusType("RESTARTED")
            == SequenceTracker::SequenceStatusType::RESTARTED);
    REQUIRE(SequenceTracker::toSequenceStatusType("UNKNOWN")
            == SequenceTracker::SequenceStatusType::UNKNOWN);
    REQUIRE(SequenceTracker::toSequenceStatusType("gap")
            == SequenceTracker::SequenceStatusType::UNKNOWN);
    REQUIRE(SequenceTracker::toSequenceStatusType("")
            == SequenceTracker::SequenceStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestSequenceTracker,
                 "First message of a stream is FIRST and sets the expectation",
                 "[SequenceTracker][testFirst]")
{
    // check an unknown stream
    REQUIRE(sequenceTracker.getExpectedSequence("topic") == static_cast<uint64_t>(0));

    // start anywhere (a late subscriber joins in the middle)
    REQUIRE(track(57) == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(sequenceTracker.getExpectedSequence("topic") == static_cast<uint64_t>(58));
    REQUIRE(track(58) == SequenceTracker::SequenceStatusType::IN_ORDER);

    // count no gap, duplicate or restart for a first message
    REQUIRE(sequenceTracker.getGapCount() == static_cast<uint64_t>(0));
    REQUIRE(sequenceTracker.getDuplicateCount() == static_cast<uint64_t>(0));
    REQUIRE(sequenceTracker.getRestartCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestSequenceTracker,
                 "Messages in order are IN_ORDER",
                 "[SequenceTracker][testInOrder]")
{
    // follow a publisher from 1
    REQUIRE(track(1) == SequenceTracker::SequenceStatusType::FIRST);
    for (uint64_t sequence = 2; sequence <= 100; ++sequence) {
        CAPTURE(sequence);
        REQUIRE(track(sequence) == SequenceTracker::SequenceStatusType::IN_ORDER);
    }
    REQUIRE(sequenceTracker.getExpectedSequence("topic") == static_cast<uint64_t>(101));
}

TEST_CASE_METHOD(TestSequenceTracker,
                 "Missing messages make a GAP with both ends of the range",
                 "[SequenceTracker][testGap]")
{
    // miss the sequences 3 and 4
    REQUIRE(track(1) == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(track(2) == SequenceTracker::SequenceStatusType::IN_ORDER);
    REQUIRE(track(5) == SequenceTracker::SequenceStatusType::GAP);
    REQUIRE(sequenceGap.firstMissing == static_cast<uint64_t>(3));
    REQUIRE(sequenceGap.lastMissing == static_cast<uint64_t>(4));
    REQUIRE(sequenceTracker.getGapCount() == static_cast<uint64_t>(1));
    REQUIRE(sequenceTracker.getExpectedSequence("topic") == static_cast<uint64_t>(6));

    // miss a single message (both ends are equal)
    REQUIRE(track(7) == SequenceTracker::SequenceStatusType::GAP);
    REQUIRE(sequenceGap.firstMissing == static_cast<uint64_t>(6));
    REQUIRE(sequenceGap.lastMissing == static_cast<uint64_t>(6));
    REQUIRE(sequenceTracker.getGapCount() == static_cast<uint64_t>(2));

    // go on in order after the gap
    REQUIRE(track(8) == SequenceTracker::SequenceStatusType::IN_ORDER);

    // miss a huge range (it is reported as a range and not walked)
    REQUIRE(track(1000000000000) == SequenceTracker::SequenceStatusType::GAP);
    REQUIRE(sequenceGap.firstMissing == static_cast<uint64_t>(9));
    REQUIRE(sequenceGap.lastMissing == static_cast<uint64_t>(999999999999));
}

TEST_CASE_METHOD(TestSequenceTracker,
                 "Other statuses leave the gap of the caller alone",
                 "[SequenceTracker][testGapUntouched]")
{
    // fill a gap and then track one message of every other status
    REQUIRE(track(1) == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(track(4) == SequenceTracker::SequenceStatusType::GAP);
    REQUIRE(track(5) == SequenceTracker::SequenceStatusType::IN_ORDER);
    REQUIRE(track(5) == SequenceTracker::SequenceStatusType::DUPLICATE);
    REQUIRE(track(1) == SequenceTracker::SequenceStatusType::RESTARTED);
    REQUIRE(sequenceTracker.track("other", 9, sequenceGap)
            == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(sequenceGap.firstMissing == static_cast<uint64_t>(2));
    REQUIRE(sequenceGap.lastMissing == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestSequenceTracker,
                 "Message that came before is a DUPLICATE and does not move the expectation",
                 "[SequenceTracker][testDuplicate]")
{
    // follow 1 to 5 and get 5 again (as a last value cache sends it)
    REQUIRE(track(1) == SequenceTracker::SequenceStatusType::FIRST);
    for (uint64_t sequence = 2; sequence <= 5; ++sequence) {
        CAPTURE(sequence);
        REQUIRE(track(sequence) == SequenceTracker::SequenceStatusType::IN_ORDER);
    }
    REQUIRE(track(5) == SequenceTracker::SequenceStatusType::DUPLICATE);
    REQUIRE(track(4) == SequenceTracker::SequenceStatusType::DUPLICATE);
    REQUIRE(track(2) == SequenceTracker::SequenceStatusType::DUPLICATE);
    REQUIRE(sequenceTracker.getDuplicateCount() == static_cast<uint64_t>(3));
    REQUIRE(sequenceTracker.getExpectedSequence("topic") == static_cast<uint64_t>(6));

    // go on in order with the next new message
    REQUIRE(track(6) == SequenceTracker::SequenceStatusType::IN_ORDER);

    // get a message below the first one of a late join
    REQUIRE(sequenceTracker.track("late", 50, sequenceGap)
            == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(sequenceTracker.track("late", 10, sequenceGap)
            == SequenceTracker::SequenceStatusType::DUPLICATE);
}

TEST_CASE_METHOD(TestSequenceTracker,
                 "Sequence 1 after later ones is RESTARTED and starts a new epoch",
                 "[SequenceTracker][testRestart]")
{
    // follow 1 to 10 and let the publisher restart
    REQUIRE(track(1) == SequenceTracker::SequenceStatusType::FIRST);
    for (uint64_t sequence = 2; sequence <= 10; ++sequence) {
        CAPTURE(sequence);
        REQUIRE(track(sequence) == SequenceTracker::SequenceStatusType::IN_ORDER);
    }
    REQUIRE(track(1) == SequenceTracker::SequenceStatusType::RESTARTED);
    REQUIRE(sequenceTracker.getRestartCount() == static_cast<uint64_t>(1));
    REQUIRE(sequenceTracker.getDuplicateCount() == static_cast<uint64_t>(0));
    REQUIRE(sequenceTracker.getExpectedSequence("topic") == static_cast<uint64_t>(2));

    // go on in the new epoch with its own gaps
    REQUIRE(track(2) == SequenceTracker::SequenceStatusType::IN_ORDER);
    REQUIRE(track(4) == SequenceTracker::SequenceStatusType::GAP);
    REQUIRE(sequenceGap.firstMissing == static_cast<uint64_t>(3));
    REQUIRE(sequenceGap.lastMissing == static_cast<uint64_t>(3));

    // restart a second time
    REQUIRE(track(1) == SequenceTracker::SequenceStatusType::RESTARTED);
    REQUIRE(sequenceTracker.getRestartCount() == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestSequenceTracker,
                 "Sequence 1 right after a first 1 is a DUPLICATE and not a restart",
                 "[SequenceTracker][testRestartLimit]")
{
    // repeat message 1 (as a last value cache does when only message 1 was published)
    REQUIRE(track(1) == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(track(1) == SequenceTracker::SequenceStatusType::DUPLICATE);
    REQUIRE(sequenceTracker.getRestartCount() == static_cast<uint64_t>(0));

    // get sequence 1 after sequence 2 (a restart)
    REQUIRE(track(2) == SequenceTracker::SequenceStatusType::IN_ORDER);
    REQUIRE(track(1) == SequenceTracker::SequenceStatusType::RESTARTED);

    // get sequence 1 below the first message of a late join (a restart as well)
    REQUIRE(sequenceTracker.track("late", 100, sequenceGap)
            == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(sequenceTracker.track("late", 1, sequenceGap)
            == SequenceTracker::SequenceStatusType::RESTARTED);
    REQUIRE(sequenceTracker.getExpectedSequence("late") == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestSequenceTracker,
                 "Sequence zero is an ordinary first message",
                 "[SequenceTracker][testZero]")
{
    // follow a publisher that starts at 0
    REQUIRE(track(0) == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(sequenceTracker.getExpectedSequence("topic") == static_cast<uint64_t>(1));
    REQUIRE(track(1) == SequenceTracker::SequenceStatusType::IN_ORDER);
    REQUIRE(track(0) == SequenceTracker::SequenceStatusType::DUPLICATE);
}

TEST_CASE_METHOD(TestSequenceTracker,
                 "Largest sequence does not wrap around to zero",
                 "[SequenceTracker][testMaximumSequence]")
{
    // reach the largest sequence (the expectation stays known)
    const uint64_t maximumSequence = std::numeric_limits<uint64_t>::max();
    REQUIRE(track(maximumSequence - 1) == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(track(maximumSequence) == SequenceTracker::SequenceStatusType::IN_ORDER);
    REQUIRE(sequenceTracker.getExpectedSequence("topic") == maximumSequence);
    REQUIRE(track(5) == SequenceTracker::SequenceStatusType::DUPLICATE);

    // miss everything up to the largest sequence
    REQUIRE(sequenceTracker.track("other", 1, sequenceGap)
            == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(sequenceTracker.track("other", maximumSequence, sequenceGap)
            == SequenceTracker::SequenceStatusType::GAP);
    REQUIRE(sequenceGap.firstMissing == static_cast<uint64_t>(2));
    REQUIRE(sequenceGap.lastMissing == maximumSequence - 1);
}

TEST_CASE_METHOD(TestSequenceTracker, "Streams are tracked apart", "[SequenceTracker][testStreams]")
{
    // follow two topics with their own numbers
    REQUIRE(sequenceTracker.track("prices", 1, sequenceGap)
            == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(sequenceTracker.track("alarms", 1, sequenceGap)
            == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(sequenceTracker.track("prices", 2, sequenceGap)
            == SequenceTracker::SequenceStatusType::IN_ORDER);
    REQUIRE(sequenceTracker.track("prices", 3, sequenceGap)
            == SequenceTracker::SequenceStatusType::IN_ORDER);
    REQUIRE(sequenceTracker.track("alarms", 3, sequenceGap)
            == SequenceTracker::SequenceStatusType::GAP);
    REQUIRE(sequenceGap.firstMissing == static_cast<uint64_t>(2));
    REQUIRE(sequenceTracker.getExpectedSequence("prices") == static_cast<uint64_t>(4));
    REQUIRE(sequenceTracker.getExpectedSequence("alarms") == static_cast<uint64_t>(4));

    // follow the empty topic like the others (names are compared byte by byte)
    REQUIRE(sequenceTracker.track("", 9, sequenceGap) == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(sequenceTracker.getExpectedSequence("") == static_cast<uint64_t>(10));
    REQUIRE(sequenceTracker.getExpectedSequence("Prices") == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestSequenceTracker,
                 "Clear forgets the streams and keeps the counters",
                 "[SequenceTracker][testClear]")
{
    // collect one of each count
    REQUIRE(track(1) == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(track(2) == SequenceTracker::SequenceStatusType::IN_ORDER);
    REQUIRE(track(2) == SequenceTracker::SequenceStatusType::DUPLICATE);
    REQUIRE(track(4) == SequenceTracker::SequenceStatusType::GAP);
    REQUIRE(track(1) == SequenceTracker::SequenceStatusType::RESTARTED);

    // start the stream again (as after a reconnect)
    sequenceTracker.clear();
    REQUIRE(sequenceTracker.getExpectedSequence("topic") == static_cast<uint64_t>(0));
    REQUIRE(track(9) == SequenceTracker::SequenceStatusType::FIRST);
    REQUIRE(sequenceTracker.getGapCount() == static_cast<uint64_t>(1));
    REQUIRE(sequenceTracker.getDuplicateCount() == static_cast<uint64_t>(1));
    REQUIRE(sequenceTracker.getRestartCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestSequenceTracker,
                 "Subscriber accounts for every message of a lossy and repeating publisher",
                 "[SequenceTracker][testPeerExchange]")
{
    // let the path drop and repeat messages of a publisher by a fixed seed
    static constexpr uint64_t sentCount = 1000;
    std::mt19937 generator(2024);
    uint64_t droppedCount = 0;
    uint64_t repeatedCount = 0;
    uint64_t missingCount = 0;
    uint64_t deliveredCount = 0;
    for (uint64_t sequence = 1; sequence <= sentCount; ++sequence) {
        CAPTURE(sequence);

        // drop a message between the first and the last one (a later message reports every drop)
        const bool dropped = sequence > 1 && sequence < sentCount && generator() % 5 == 0;
        if (dropped) {
            ++droppedCount;
            continue;
        }

        // track the message and count what a gap reports missing
        const SequenceTracker::SequenceStatusType sequenceStatusType = track(sequence);
        REQUIRE_FALSE(sequenceStatusType == SequenceTracker::SequenceStatusType::DUPLICATE);
        ++deliveredCount;
        if (sequenceStatusType == SequenceTracker::SequenceStatusType::GAP) {
            missingCount += sequenceGap.lastMissing - sequenceGap.firstMissing + 1;
        }

        // repeat the message late (as a last value cache sends it)
        if (generator() % 7 == 0) {
            ++repeatedCount;
            REQUIRE(track(sequence) == SequenceTracker::SequenceStatusType::DUPLICATE);
        }
    }

    // check that every message is delivered or reported missing
    WARN("dropped " << droppedCount << " and repeated " << repeatedCount << " of " << sentCount);
    REQUIRE(droppedCount > static_cast<uint64_t>(0));
    REQUIRE(repeatedCount > static_cast<uint64_t>(0));
    REQUIRE(deliveredCount + missingCount == sentCount);
    REQUIRE(missingCount == droppedCount);
    REQUIRE(sequenceTracker.getDuplicateCount() == repeatedCount);
    REQUIRE(sequenceTracker.getExpectedSequence("topic") == sentCount + 1);
    REQUIRE(sequenceTracker.getRestartCount() == static_cast<uint64_t>(0));
}
