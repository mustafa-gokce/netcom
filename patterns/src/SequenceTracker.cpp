#include "../include/SequenceTracker.h"

#include <limits>

namespace netcom::SequenceTracker {

std::string_view fromSequenceStatusType(const SequenceStatusType sequenceStatusType)
{
    switch (sequenceStatusType) {
    case SequenceStatusType::FIRST: {
        return {"FIRST"};
    }
    case SequenceStatusType::IN_ORDER: {
        return {"IN_ORDER"};
    }
    case SequenceStatusType::GAP: {
        return {"GAP"};
    }
    case SequenceStatusType::DUPLICATE: {
        return {"DUPLICATE"};
    }
    case SequenceStatusType::RESTARTED: {
        return {"RESTARTED"};
    }
    case SequenceStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

SequenceStatusType toSequenceStatusType(const std::string_view sequenceStatusType)
{
    if (sequenceStatusType == std::string_view("FIRST")) {
        return SequenceStatusType::FIRST;
    }
    if (sequenceStatusType == std::string_view("IN_ORDER")) {
        return SequenceStatusType::IN_ORDER;
    }
    if (sequenceStatusType == std::string_view("GAP")) {
        return SequenceStatusType::GAP;
    }
    if (sequenceStatusType == std::string_view("DUPLICATE")) {
        return SequenceStatusType::DUPLICATE;
    }
    if (sequenceStatusType == std::string_view("RESTARTED")) {
        return SequenceStatusType::RESTARTED;
    }
    return SequenceStatusType::UNKNOWN;
}

SequenceTracker::SequenceTracker()
    : expectedSequences()
    , gapCount(0)
    , duplicateCount(0)
    , restartCount(0)
{}

SequenceTracker::~SequenceTracker() {}

SequenceStatusType SequenceTracker::track(const std::string &stream,
                                          const uint64_t sequence,
                                          SequenceGap &sequenceGap)
{
    // get the next expected sequence without a wrap to zero
    const uint64_t nextSequence = sequence == std::numeric_limits<uint64_t>::max() ? sequence
                                                                                   : sequence + 1;

    // the first message of a stream sets the expectation
    const std::map<std::string, uint64_t>::iterator &iterator = this->expectedSequences.find(stream);
    if (iterator == this->expectedSequences.end()) {
        this->expectedSequences.emplace(stream, nextSequence);
        return SequenceStatusType::FIRST;
    }

    // the expected message moves the expectation on
    uint64_t &expectedSequence = iterator->second;
    if (sequence == expectedSequence) {
        expectedSequence = nextSequence;
        return SequenceStatusType::IN_ORDER;
    }

    // a later message reports the missing range and moves the expectation past itself
    if (sequence > expectedSequence) {
        sequenceGap.firstMissing = expectedSequence;
        sequenceGap.lastMissing = sequence - 1;
        expectedSequence = nextSequence;
        ++this->gapCount;
        return SequenceStatusType::GAP;
    }

    /*
     * Sequence 1 after sequence 2 or a later one starts the new epoch of a restarted publisher.
     * Sequence 1 right after a first 1 is a repeat, as a last value cache sends it when only 1 was published.
     */
    if (sequence == 1 && expectedSequence > 2) {
        expectedSequence = nextSequence;
        ++this->restartCount;
        return SequenceStatusType::RESTARTED;
    }

    // drop any other older message as a duplicate
    ++this->duplicateCount;
    return SequenceStatusType::DUPLICATE;
}

void SequenceTracker::clear()
{
    // forget the streams and keep the counters
    this->expectedSequences.clear();
}

uint64_t SequenceTracker::getExpectedSequence(const std::string &stream) const
{
    // stream must be known
    const std::map<std::string, uint64_t>::const_iterator &iterator = this->expectedSequences.find(
        stream);
    if (iterator == this->expectedSequences.cend()) {
        return 0;
    }

    // expose the expected sequence
    return iterator->second;
}

uint64_t SequenceTracker::getGapCount() const
{
    // expose the number of gaps
    return this->gapCount;
}

uint64_t SequenceTracker::getDuplicateCount() const
{
    // expose the number of duplicates
    return this->duplicateCount;
}

uint64_t SequenceTracker::getRestartCount() const
{
    // expose the number of restarts
    return this->restartCount;
}

} // namespace netcom::SequenceTracker
