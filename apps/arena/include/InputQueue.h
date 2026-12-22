#ifndef NETCOM_INPUT_QUEUE_H
#define NETCOM_INPUT_QUEUE_H

#include <cstddef>
#include <cstdint>
#include <map>

#include "../include/ArenaDefinitions.h"

namespace netcom::InputQueue {

/*
 * Input of a player waiting for its tick.
 */
struct QueuedInput
{
    uint64_t sequence = 0;  // input sequence of the session
    uint64_t tick = 0;      // tick that the input is for
    uint8_t inputFlags = 0; // input flags
    bool movedLate = false; // late input moved to the current tick
};

class InputQueue final
{
public:
    /*
     * Inputs of one player by tick, the validation of every input before the world sees it (added in L097, checks L105).
     * The checks run in this order: flags, sequence, tick window, one input per tick, capacity.
     * The sequence must rise, so a replayed or duplicated input is refused.
     * An input more than the lead ahead of the room tick is refused, so a client can not queue a long burst for later.
     * A late input within the lag moves to the current tick, a later one is refused, the room never rewinds.
     * Each tick takes one input, so a speed hack that sends more inputs per tick moves no faster.
     * An input on time takes its tick over from a late input moved there, the newer intent of the player wins.
     * A late input that finds the current tick taken is refused as TOO_LATE, it is no cheat.
     * Every refusal is counted, the room kicks a session whose refusals other than TOO_LATE reach the kick count.
     */
    explicit InputQueue(size_t capacity, uint32_t maximumLeadTicks, uint32_t maximumLagTicks);
    ~InputQueue();

    // delete copy constructor and copy assignment operator
    InputQueue(const InputQueue &) = delete;
    InputQueue &operator=(const InputQueue &) = delete;

    // delete move constructor and move assignment operator
    InputQueue(InputQueue &&) = delete;
    InputQueue &operator=(InputQueue &&) = delete;

public:
    /*
     * Check an input against the current room tick and queue it, get the verdict.
     */
    [[nodiscard]] ArenaDefinitions::InputVerdictType push(uint64_t currentTick,
                                                          const QueuedInput &queuedInput);

    /*
     * Take the input of the tick and drop older ones, get false when the tick has no input.
     */
    [[nodiscard]] bool pop(uint64_t tick, QueuedInput &queuedInput);

    /*
     * Drop every queued input, the sequence check stays, so a resumed session can not replay old inputs.
     */
    void clear();

public:
    /*
     * Get the highest accepted input sequence, zero before the first.
     */
    [[nodiscard]] uint64_t getAcceptedSequence() const;

    /*
     * Get the sequence of the last input taken for a tick, the acknowledgement of the snapshots.
     */
    [[nodiscard]] uint64_t getAppliedSequence() const;

    /*
     * Get the number of queued inputs.
     */
    [[nodiscard]] size_t getSize() const;

    /*
     * Get the number of refused inputs.
     */
    [[nodiscard]] uint64_t getRefusedCount() const;

    /*
     * Get the number of late inputs moved to the current tick.
     */
    [[nodiscard]] uint64_t getMovedCount() const;

private:
    const size_t capacity;                        // queued inputs at most
    const uint32_t maximumLeadTicks;              // ticks that an input may lie ahead
    const uint32_t maximumLagTicks;               // ticks that a late input may lie behind
    std::map<uint64_t, QueuedInput> queuedInputs; // queued inputs by tick
    uint64_t acceptedSequence;                    // highest accepted sequence
    uint64_t appliedSequence;                     // sequence of the last input taken
    uint64_t refusedCount;                        // refused inputs
    uint64_t movedCount;                          // late inputs moved to the current tick
};

} // namespace netcom::InputQueue

#endif // NETCOM_INPUT_QUEUE_H
