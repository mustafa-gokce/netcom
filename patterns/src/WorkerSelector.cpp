#include "../include/WorkerSelector.h"

#include <algorithm>
#include <numeric>
#include <string>

#include "../../core/include/Utils.h"

namespace netcom::WorkerSelector {

std::string_view fromSelectionStrategyType(const SelectionStrategyType selectionStrategyType)
{
    switch (selectionStrategyType) {
    case SelectionStrategyType::ROUND_ROBIN: {
        return {"ROUND_ROBIN"};
    }
    case SelectionStrategyType::LEAST_RECENTLY_USED: {
        return {"LEAST_RECENTLY_USED"};
    }
    case SelectionStrategyType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

SelectionStrategyType toSelectionStrategyType(const std::string_view selectionStrategyType)
{
    if (selectionStrategyType == std::string_view("ROUND_ROBIN")) {
        return SelectionStrategyType::ROUND_ROBIN;
    }
    if (selectionStrategyType == std::string_view("LEAST_RECENTLY_USED")) {
        return SelectionStrategyType::LEAST_RECENTLY_USED;
    }
    return SelectionStrategyType::UNKNOWN;
}

WorkerSelector::WorkerSelector(const SelectionStrategyType selectionStrategyType,
                               const uint32_t seed)
    : selectionStrategyType(selectionStrategyType)
    , randomGenerator(seed)
    , workerLoads()
    , readyQueue()
    , nextWorkerIndex(0)
{
    // warn the user about a strategy that selects no worker
    if (this->selectionStrategyType == SelectionStrategyType::UNKNOWN) {
        Utils::logWarning("WorkerSelector selects no worker with the UNKNOWN strategy");
    }
}

WorkerSelector::~WorkerSelector() {}

size_t WorkerSelector::addWorker()
{
    // the new worker has no credit until its READY message
    this->workerLoads.push_back(WorkerLoad{0, 0, true});

    // expose the index of the worker
    return this->workerLoads.size() - 1;
}

void WorkerSelector::removeWorker(const size_t workerIndex)
{
    // worker must be active
    if (!this->getActive(workerIndex)) {
        // warn the user
        const std::string warningMessage = "WorkerSelector can not remove the unknown worker "
                                           + std::to_string(workerIndex);
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // forget the credit and the requests in flight of the worker
    this->workerLoads[workerIndex] = WorkerLoad();

    // drop the entries of the worker from the ready queue
    this->readyQueue.erase(std::remove(this->readyQueue.begin(),
                                       this->readyQueue.end(),
                                       workerIndex),
                           this->readyQueue.end());
}

void WorkerSelector::addCredit(const size_t workerIndex, const uint32_t credit)
{
    // worker must be active
    if (!this->getActive(workerIndex)) {
        // warn the user
        const std::string warningMessage
            = "WorkerSelector ignores the credit of the unknown worker "
              + std::to_string(workerIndex);
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // keep the credit and the requests in flight of the worker within the limit
    static constexpr uint32_t maximumWorkerCredit = 1024;
    WorkerLoad &workerLoad = this->workerLoads[workerIndex];
    const uint32_t freeCredit = maximumWorkerCredit - workerLoad.credit - workerLoad.loadCount;
    const uint32_t addedCredit = std::min(credit, freeCredit);
    if (addedCredit < credit) {
        // warn the user
        const std::string warningMessage = "WorkerSelector cuts the credit "
                                           + std::to_string(credit) + " of the worker "
                                           + std::to_string(workerIndex) + " to "
                                           + std::to_string(addedCredit);
        Utils::logWarning(warningMessage);
    }

    // one ready entry for every credit
    workerLoad.credit += addedCredit;
    this->readyQueue.insert(this->readyQueue.end(), addedCredit, workerIndex);
}

bool WorkerSelector::select([[maybe_unused]] const uint64_t key, size_t &workerIndex)
{
    // pick the worker by the strategy
    size_t pickedIndex = 0;
    bool picked = false;
    switch (this->selectionStrategyType) {
    case SelectionStrategyType::ROUND_ROBIN: {
        picked = this->selectRoundRobin(pickedIndex);
        break;
    }
    case SelectionStrategyType::LEAST_RECENTLY_USED: {
        picked = this->selectLeastRecentlyUsed(pickedIndex);
        break;
    }
    case SelectionStrategyType::UNKNOWN:
    default: {
        break;
    }
    }

    // a worker with credit must exist
    if (!picked) {
        return false;
    }

    // take one credit and one ready entry
    WorkerLoad &workerLoad = this->workerLoads[pickedIndex];
    --workerLoad.credit;
    ++workerLoad.loadCount;
    this->readyQueue.erase(std::find(this->readyQueue.begin(), this->readyQueue.end(), pickedIndex));

    // expose the worker
    workerIndex = pickedIndex;
    return true;
}

void WorkerSelector::setCompleted(const size_t workerIndex)
{
    // worker must be active
    if (!this->getActive(workerIndex)) {
        // warn the user
        const std::string warningMessage
            = "WorkerSelector ignores the answer of the unknown worker "
              + std::to_string(workerIndex);
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // worker must have a request in flight
    WorkerLoad &workerLoad = this->workerLoads[workerIndex];
    if (workerLoad.loadCount == 0) {
        // warn the user
        const std::string warningMessage = "WorkerSelector ignores an answer of the worker "
                                           + std::to_string(workerIndex)
                                           + " without a request in flight";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // the credit returns to the end of the ready queue
    --workerLoad.loadCount;
    ++workerLoad.credit;
    this->readyQueue.push_back(workerIndex);
}

SelectionStrategyType WorkerSelector::getSelectionStrategyType() const
{
    // expose the selection strategy
    return this->selectionStrategyType;
}

WorkerLoad WorkerSelector::getWorkerLoad(const size_t workerIndex) const
{
    // unknown index is inactive
    if (workerIndex >= this->workerLoads.size()) {
        return WorkerLoad();
    }

    // expose the load
    return this->workerLoads[workerIndex];
}

size_t WorkerSelector::getWorkerCount() const
{
    // count the active workers
    return static_cast<size_t>(
        std::count_if(this->workerLoads.cbegin(),
                      this->workerLoads.cend(),
                      [](const WorkerLoad &workerLoad) { return workerLoad.active; }));
}

uint64_t WorkerSelector::getCredit() const
{
    // expose the total credit of the workers
    return std::accumulate(this->workerLoads.cbegin(),
                           this->workerLoads.cend(),
                           static_cast<uint64_t>(0),
                           [](const uint64_t totalCredit, const WorkerLoad &workerLoad) {
                               return totalCredit + workerLoad.credit;
                           });
}

bool WorkerSelector::getActive(const size_t workerIndex) const
{
    // expose whether the index is known and the worker alive
    return workerIndex < this->workerLoads.size() && this->workerLoads[workerIndex].active;
}

bool WorkerSelector::selectRoundRobin(size_t &workerIndex)
{
    // walk once around the workers from the next index
    const size_t workerCount = this->workerLoads.size();
    for (size_t step = 0; step < workerCount; ++step) {
        const size_t index = (this->nextWorkerIndex + step) % workerCount;

        // skip a worker without credit
        if (this->workerLoads[index].credit == 0) {
            continue;
        }

        // the next round starts after this worker
        this->nextWorkerIndex = (index + 1) % workerCount;
        workerIndex = index;
        return true;
    }

    // no worker has credit
    return false;
}

bool WorkerSelector::selectLeastRecentlyUsed(size_t &workerIndex) const
{
    // the ready queue must hold a worker
    if (this->readyQueue.empty()) {
        return false;
    }

    // the worker that waited longest
    workerIndex = this->readyQueue.front();
    return true;
}

} // namespace netcom::WorkerSelector
