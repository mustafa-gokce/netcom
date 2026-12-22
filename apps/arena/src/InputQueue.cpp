#include "../include/InputQueue.h"

namespace netcom::InputQueue {

InputQueue::InputQueue(const size_t capacity,
                       const uint32_t maximumLeadTicks,
                       const uint32_t maximumLagTicks)
    : capacity(capacity)
    , maximumLeadTicks(maximumLeadTicks)
    , maximumLagTicks(maximumLagTicks)
    , queuedInputs()
    , acceptedSequence(0)
    , appliedSequence(0)
    , refusedCount(0)
    , movedCount(0)
{}

InputQueue::~InputQueue() {}

ArenaDefinitions::InputVerdictType InputQueue::push(const uint64_t currentTick,
                                                    const QueuedInput &queuedInput)
{
    // flags must be defined bits only
    if ((queuedInput.inputFlags & static_cast<uint8_t>(~ArenaDefinitions::INPUT_FLAG_MASK)) != 0) {
        ++this->refusedCount;
        return ArenaDefinitions::InputVerdictType::INVALID_FLAGS;
    }

    // sequence must rise, a replayed or duplicated input is refused
    if (queuedInput.sequence <= this->acceptedSequence) {
        ++this->refusedCount;
        return ArenaDefinitions::InputVerdictType::DUPLICATE;
    }

    // tick must lie within the window around the room tick
    uint64_t inputTick = queuedInput.tick;
    bool movedLate = false;
    if (inputTick > currentTick) {
        // the room never queues a burst for later
        if (inputTick - currentTick > this->maximumLeadTicks) {
            ++this->refusedCount;
            return ArenaDefinitions::InputVerdictType::TOO_EARLY;
        }
    } else if (inputTick < currentTick) {
        // a late input within the lag moves to the current tick, a later one is lost
        if (currentTick - inputTick > this->maximumLagTicks) {
            ++this->refusedCount;
            return ArenaDefinitions::InputVerdictType::TOO_LATE;
        }
        inputTick = currentTick;
        movedLate = true;
    }

    // tick takes one input, a speed hack that sends more per tick moves no faster
    const std::map<uint64_t, QueuedInput>::iterator queuedIterator = this->queuedInputs.find(
        inputTick);
    const bool replacing = queuedIterator != this->queuedInputs.end() && !movedLate
                           && queuedIterator->second.movedLate;
    if (queuedIterator != this->queuedInputs.end() && !replacing) {
        ++this->refusedCount;

        // a late input that finds the current tick taken came behind another input, it is late and no cheat
        if (movedLate) {
            return ArenaDefinitions::InputVerdictType::TOO_LATE;
        }
        return ArenaDefinitions::InputVerdictType::OVER_RATE;
    }

    // queue must have room, an input that replaces a moved one takes none
    if (!replacing && this->queuedInputs.size() >= this->capacity) {
        ++this->refusedCount;
        return ArenaDefinitions::InputVerdictType::QUEUE_FULL;
    }

    // queue the input for its tick and remember its sequence
    QueuedInput accepted = queuedInput;
    accepted.tick = inputTick;
    accepted.movedLate = movedLate;
    this->queuedInputs[inputTick] = accepted;
    this->acceptedSequence = queuedInput.sequence;
    if (movedLate) {
        ++this->movedCount;
        return ArenaDefinitions::InputVerdictType::MOVED_LATE;
    }
    return ArenaDefinitions::InputVerdictType::ACCEPTED;
}

bool InputQueue::pop(const uint64_t tick, QueuedInput &queuedInput)
{
    // inputs of older ticks are lost, the room does not rewind
    this->queuedInputs.erase(this->queuedInputs.begin(), this->queuedInputs.lower_bound(tick));

    // tick must have an input
    const std::map<uint64_t, QueuedInput>::iterator &iterator = this->queuedInputs.find(tick);
    if (iterator == this->queuedInputs.end()) {
        return false;
    }

    // take the input and remember its sequence for the acknowledgement
    queuedInput = iterator->second;
    this->appliedSequence = queuedInput.sequence;
    this->queuedInputs.erase(iterator);
    return true;
}

void InputQueue::clear()
{
    // drop the inputs, the accepted sequence stays so that a resumed session can not replay old inputs
    this->queuedInputs.clear();
}

uint64_t InputQueue::getAcceptedSequence() const
{
    // expose the highest accepted sequence
    return this->acceptedSequence;
}

uint64_t InputQueue::getAppliedSequence() const
{
    // expose the sequence of the last input taken
    return this->appliedSequence;
}

size_t InputQueue::getSize() const
{
    // expose the queued inputs
    return this->queuedInputs.size();
}

uint64_t InputQueue::getRefusedCount() const
{
    // expose the refused inputs
    return this->refusedCount;
}

uint64_t InputQueue::getMovedCount() const
{
    // expose the moved inputs
    return this->movedCount;
}

} // namespace netcom::InputQueue
