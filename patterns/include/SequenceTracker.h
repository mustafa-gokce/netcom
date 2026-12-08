#ifndef NETCOM_SEQUENCE_TRACKER_H
#define NETCOM_SEQUENCE_TRACKER_H

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace netcom::SequenceTracker {

/*
 * Sequence status type.
 */
enum class SequenceStatusType : uint8_t {
    UNKNOWN = 0,   // unknown sequence status
    FIRST = 1,     // first message of a stream
    IN_ORDER = 2,  // message with the expected sequence
    GAP = 3,       // message after missing ones
    DUPLICATE = 4, // message below the expected sequence but no restart, the subscriber drops it
    RESTARTED = 5, // sequence 1 after sequence 2 or later, the publisher restarted
};

/*
 * Sequence status type to string.
 */
std::string_view fromSequenceStatusType(SequenceStatusType sequenceStatusType);

/*
 * String to sequence status type.
 */
SequenceStatusType toSequenceStatusType(std::string_view sequenceStatusType);

/*
 * Missing sequences of a gap, both ends included.
 */
struct SequenceGap
{
    uint64_t firstMissing = 0; // first missing sequence
    uint64_t lastMissing = 0;  // last missing sequence
};

class SequenceTracker final
{
public:
    /*
     * Pure tracker of the next expected sequence per stream, a publisher numbers each topic from 1.
     */
    SequenceTracker();
    ~SequenceTracker();

    // delete copy constructor and copy assignment operator
    SequenceTracker(const SequenceTracker &) = delete;
    SequenceTracker &operator=(const SequenceTracker &) = delete;

    // delete move constructor and move assignment operator
    SequenceTracker(SequenceTracker &&) = delete;
    SequenceTracker &operator=(SequenceTracker &&) = delete;

public:
    /*
     * Track the sequence of a message of a stream and fill the gap for GAP.
     */
    [[nodiscard]] SequenceStatusType track(const std::string &stream,
                                           uint64_t sequence,
                                           SequenceGap &sequenceGap);

    /*
     * Forget every stream.
     */
    void clear();

public:
    /*
     * Get the next expected sequence of a stream, zero for an unknown one.
     */
    [[nodiscard]] uint64_t getExpectedSequence(const std::string &stream) const;

    /*
     * Get the number of gaps.
     */
    [[nodiscard]] uint64_t getGapCount() const;

    /*
     * Get the number of duplicates.
     */
    [[nodiscard]] uint64_t getDuplicateCount() const;

    /*
     * Get the number of publisher restarts.
     */
    [[nodiscard]] uint64_t getRestartCount() const;

private:
    std::map<std::string, uint64_t> expectedSequences; // next expected sequence of every stream
    uint64_t gapCount;                                 // gaps
    uint64_t duplicateCount;                           // duplicates
    uint64_t restartCount;                             // publisher restarts
};

} // namespace netcom::SequenceTracker

#endif // NETCOM_SEQUENCE_TRACKER_H
