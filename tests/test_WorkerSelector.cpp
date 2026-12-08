#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../patterns/include/WorkerSelector.h"

using namespace netcom;

class TestWorkerSelector
{
public:
    /*
     * Worker selector test fixture.
     */
    TestWorkerSelector() = default;
    ~TestWorkerSelector() = default;

    /*
     * Get the strategies that select a worker.
     */
    [[nodiscard]] static std::vector<WorkerSelector::SelectionStrategyType> getStrategies()
    {
        // expose every known strategy
        return std::vector<WorkerSelector::SelectionStrategyType>(
            {WorkerSelector::SelectionStrategyType::ROUND_ROBIN,
             WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED});
    }

    /*
     * Add workers that each send a READY message with the same credit.
     */
    static void addWorkers(WorkerSelector::WorkerSelector &workerSelector,
                           const size_t workerCount,
                           const uint32_t credit)
    {
        // add one worker after the other
        for (size_t workerNumber = 0; workerNumber < workerCount; ++workerNumber) {
            const size_t workerIndex = workerSelector.addWorker();
            workerSelector.addCredit(workerIndex, credit);
        }
    }

    /*
     * Add workers without credit that get the indexes from zero.
     */
    static void addIdleWorkers(WorkerSelector::WorkerSelector &workerSelector,
                               const size_t workerCount)
    {
        // add one worker after the other
        for (size_t workerNumber = 0; workerNumber < workerCount; ++workerNumber) {
            REQUIRE(workerSelector.addWorker() == workerNumber);
        }
    }

    /*
     * Select workers until a request is refused or the count is reached.
     * Get the selected indexes in order.
     */
    [[nodiscard]] static std::vector<size_t> selectWorkers(
        WorkerSelector::WorkerSelector &workerSelector, const size_t count, const uint64_t key = 0)
    {
        // select one request after the other
        std::vector<size_t> workerIndexes;
        size_t workerIndex = 0;
        while (workerIndexes.size() < count && workerSelector.select(key, workerIndex)) {
            workerIndexes.push_back(workerIndex);
        }

        // expose the selected workers
        return workerIndexes;
    }

    // delete copy and move operators
    TestWorkerSelector(const TestWorkerSelector &other) = delete;
    TestWorkerSelector &operator=(const TestWorkerSelector &other) = delete;
    TestWorkerSelector(TestWorkerSelector &&other) noexcept = delete;
    TestWorkerSelector &operator=(TestWorkerSelector &&other) noexcept = delete;

protected:
    static constexpr uint32_t Seed = 42;                  // seed of the random generator
    static constexpr uint32_t MaximumWorkerCredit = 1024; // credit limit of one worker
};

TEST_CASE_METHOD(TestWorkerSelector,
                 "Strategy types convert to strings and back",
                 "[WorkerSelector][testStrategyConversion]")
{
    REQUIRE(WorkerSelector::fromSelectionStrategyType(WorkerSelector::SelectionStrategyType::UNKNOWN)
            == std::string_view("UNKNOWN"));
    REQUIRE(WorkerSelector::fromSelectionStrategyType(
                WorkerSelector::SelectionStrategyType::ROUND_ROBIN)
            == std::string_view("ROUND_ROBIN"));
    REQUIRE(WorkerSelector::fromSelectionStrategyType(
                WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED)
            == std::string_view("LEAST_RECENTLY_USED"));
    REQUIRE(WorkerSelector::fromSelectionStrategyType(
                static_cast<WorkerSelector::SelectionStrategyType>(200))
            == std::string_view("UNKNOWN"));
    REQUIRE(WorkerSelector::toSelectionStrategyType("ROUND_ROBIN")
            == WorkerSelector::SelectionStrategyType::ROUND_ROBIN);
    REQUIRE(WorkerSelector::toSelectionStrategyType("LEAST_RECENTLY_USED")
            == WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED);
    REQUIRE(WorkerSelector::toSelectionStrategyType("UNKNOWN")
            == WorkerSelector::SelectionStrategyType::UNKNOWN);
    REQUIRE(WorkerSelector::toSelectionStrategyType("round_robin")
            == WorkerSelector::SelectionStrategyType::UNKNOWN);
    REQUIRE(WorkerSelector::toSelectionStrategyType("")
            == WorkerSelector::SelectionStrategyType::UNKNOWN);
}

TEST_CASE_METHOD(TestWorkerSelector,
                 "New selector knows no worker and refuses every request",
                 "[WorkerSelector][testEmpty]")
{
    // check every strategy without a worker (the output index stays as it was)
    const std::vector<WorkerSelector::SelectionStrategyType> strategies = getStrategies();
    std::for_each(strategies.cbegin(),
                  strategies.cend(),
                  [](const WorkerSelector::SelectionStrategyType selectionStrategyType) {
                      CAPTURE(WorkerSelector::fromSelectionStrategyType(selectionStrategyType));
                      WorkerSelector::WorkerSelector workerSelector(selectionStrategyType, Seed);
                      REQUIRE(workerSelector.getSelectionStrategyType() == selectionStrategyType);
                      REQUIRE(workerSelector.getWorkerCount() == static_cast<size_t>(0));
                      REQUIRE(workerSelector.getCredit() == static_cast<uint64_t>(0));
                      size_t workerIndex = 77;
                      REQUIRE_FALSE(workerSelector.select(5, workerIndex));
                      REQUIRE(workerIndex == static_cast<size_t>(77));
                  });
}

TEST_CASE_METHOD(TestWorkerSelector,
                 "Selector of the unknown strategy refuses even with credit",
                 "[WorkerSelector][testUnknownStrategy]")
{
    // give two workers credit
    WorkerSelector::WorkerSelector workerSelector(WorkerSelector::SelectionStrategyType::UNKNOWN,
                                                  Seed);
    addWorkers(workerSelector, 2, 3);

    // nothing is selected and no credit is taken
    size_t workerIndex = 0;
    REQUIRE_FALSE(workerSelector.select(0, workerIndex));
    REQUIRE(workerSelector.getCredit() == static_cast<uint64_t>(6));
}

TEST_CASE_METHOD(TestWorkerSelector,
                 "Added worker has no credit until its READY message",
                 "[WorkerSelector][testCredit]")
{
    // add a worker
    WorkerSelector::WorkerSelector workerSelector(WorkerSelector::SelectionStrategyType::ROUND_ROBIN,
                                                  Seed);
    const size_t workerIndex = workerSelector.addWorker();
    REQUIRE(workerIndex == static_cast<size_t>(0));
    REQUIRE(workerSelector.getWorkerCount() == static_cast<size_t>(1));
    REQUIRE(workerSelector.getWorkerLoad(workerIndex).active);
    REQUIRE(workerSelector.getWorkerLoad(workerIndex).credit == static_cast<uint32_t>(0));
    REQUIRE(workerSelector.getWorkerLoad(workerIndex).loadCount == static_cast<uint32_t>(0));

    // select nothing without credit
    size_t selectedIndex = 0;
    REQUIRE_FALSE(workerSelector.select(0, selectedIndex));

    // take both credits of a READY with a credit of two
    workerSelector.addCredit(workerIndex, 2);
    REQUIRE(workerSelector.getCredit() == static_cast<uint64_t>(2));
    REQUIRE(workerSelector.select(0, selectedIndex));
    REQUIRE(selectedIndex == workerIndex);
    REQUIRE(workerSelector.getWorkerLoad(workerIndex).credit == static_cast<uint32_t>(1));
    REQUIRE(workerSelector.getWorkerLoad(workerIndex).loadCount == static_cast<uint32_t>(1));
    REQUIRE(workerSelector.select(0, selectedIndex));
    REQUIRE_FALSE(workerSelector.select(0, selectedIndex));
    REQUIRE(workerSelector.getCredit() == static_cast<uint64_t>(0));
    REQUIRE(workerSelector.getWorkerLoad(workerIndex).loadCount == static_cast<uint32_t>(2));

    // return the credit with every answer
    workerSelector.setCompleted(workerIndex);
    REQUIRE(workerSelector.getCredit() == static_cast<uint64_t>(1));
    REQUIRE(workerSelector.getWorkerLoad(workerIndex).loadCount == static_cast<uint32_t>(1));
    workerSelector.setCompleted(workerIndex);
    REQUIRE(workerSelector.getCredit() == static_cast<uint64_t>(2));
    REQUIRE(workerSelector.getWorkerLoad(workerIndex).loadCount == static_cast<uint32_t>(0));
}

TEST_CASE_METHOD(TestWorkerSelector,
                 "Answer without a request and credit of an unknown worker change nothing",
                 "[WorkerSelector][testCompletedLimits]")
{
    // give one worker credit
    WorkerSelector::WorkerSelector
        workerSelector(WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED, Seed);
    addWorkers(workerSelector, 1, 2);

    // answer without a request (no credit is created)
    workerSelector.setCompleted(0);
    workerSelector.setCompleted(99);
    REQUIRE(workerSelector.getCredit() == static_cast<uint64_t>(2));
    REQUIRE(workerSelector.getWorkerLoad(0).loadCount == static_cast<uint32_t>(0));

    // give credit to an unknown worker
    workerSelector.addCredit(99, 5);
    REQUIRE(workerSelector.getCredit() == static_cast<uint64_t>(2));
    REQUIRE(workerSelector.getWorkerCount() == static_cast<size_t>(1));
    REQUIRE_FALSE(workerSelector.getWorkerLoad(99).active);
    REQUIRE(workerSelector.getWorkerLoad(99).credit == static_cast<uint32_t>(0));
}

TEST_CASE_METHOD(TestWorkerSelector,
                 "Credit and requests in flight of one worker stay within the limit",
                 "[WorkerSelector][testCreditLimit]")
{
    // send a wrong READY with a huge credit (it must not fill the memory)
    WorkerSelector::WorkerSelector
        workerSelector(WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED, Seed);
    const size_t workerIndex = workerSelector.addWorker();
    workerSelector.addCredit(workerIndex, 0xFFFFFFFF);
    REQUIRE(workerSelector.getWorkerLoad(workerIndex).credit == MaximumWorkerCredit);
    workerSelector.addCredit(workerIndex, 5);
    REQUIRE(workerSelector.getWorkerLoad(workerIndex).credit == MaximumWorkerCredit);

    // send a READY while requests are in flight (the window is full)
    REQUIRE(selectWorkers(workerSelector, 10).size() == static_cast<size_t>(10));
    workerSelector.addCredit(workerIndex, 100);
    REQUIRE(workerSelector.getWorkerLoad(workerIndex).credit == MaximumWorkerCredit - 10);
    REQUIRE(workerSelector.getWorkerLoad(workerIndex).loadCount == static_cast<uint32_t>(10));

    // answer every request (the answers fill the window again but never beyond it)
    for (size_t answer = 0; answer < 10; ++answer) {
        workerSelector.setCompleted(workerIndex);
    }
    REQUIRE(workerSelector.getWorkerLoad(workerIndex).credit == MaximumWorkerCredit);
    REQUIRE(workerSelector.getCredit() == static_cast<uint64_t>(MaximumWorkerCredit));

    // give no credit
    workerSelector.addCredit(workerIndex, 0);
    REQUIRE(workerSelector.getCredit() == static_cast<uint64_t>(MaximumWorkerCredit));
}

TEST_CASE_METHOD(TestWorkerSelector,
                 "ROUND_ROBIN takes the next worker with credit in index order",
                 "[WorkerSelector][testRoundRobin]")
{
    // give three workers two credits each
    WorkerSelector::WorkerSelector workerSelector(WorkerSelector::SelectionStrategyType::ROUND_ROBIN,
                                                  Seed);
    addWorkers(workerSelector, 3, 2);

    // check the exact order and the refusal
    const std::vector<size_t> expectedIndexes = {0, 1, 2, 0, 1, 2};
    REQUIRE(selectWorkers(workerSelector, 10) == expectedIndexes);
    REQUIRE(workerSelector.getCredit() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestWorkerSelector,
                 "ROUND_ROBIN skips workers without credit and goes on after the last taken",
                 "[WorkerSelector][testRoundRobinSkip]")
{
    // give no credit to worker 1 and more to worker 3
    WorkerSelector::WorkerSelector workerSelector(WorkerSelector::SelectionStrategyType::ROUND_ROBIN,
                                                  Seed);
    addIdleWorkers(workerSelector, 4);
    workerSelector.addCredit(0, 1);
    workerSelector.addCredit(2, 1);
    workerSelector.addCredit(3, 3);

    // take 0, 2 and 3 (then the walk wraps to 3 as 0 and 2 have no credit left)
    const std::vector<size_t> expectedIndexes = {0, 2, 3, 3, 3};
    REQUIRE(selectWorkers(workerSelector, 10) == expectedIndexes);

    // let a worker with new credit join the walk at its index
    workerSelector.addCredit(1, 1);
    workerSelector.addCredit(0, 1);
    const std::vector<size_t> expectedLaterIndexes = {0, 1};
    REQUIRE(selectWorkers(workerSelector, 10) == expectedLaterIndexes);
}

TEST_CASE_METHOD(TestWorkerSelector,
                 "LEAST_RECENTLY_USED takes the worker that waited longest",
                 "[WorkerSelector][testLeastRecentlyUsed]")
{
    // let the READY messages arrive in the order 2, 0 and 1
    WorkerSelector::WorkerSelector
        workerSelector(WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED, Seed);
    addIdleWorkers(workerSelector, 3);
    workerSelector.addCredit(2, 1);
    workerSelector.addCredit(0, 1);
    workerSelector.addCredit(1, 1);

    // select in the queue order (not the index order)
    const std::vector<size_t> expectedIndexes = {2, 0, 1};
    REQUIRE(selectWorkers(workerSelector, 10) == expectedIndexes);

    // select in the order of the answers 1, 2 and 0
    workerSelector.setCompleted(1);
    workerSelector.setCompleted(2);
    workerSelector.setCompleted(0);
    const std::vector<size_t> expectedAgainIndexes = {1, 2, 0};
    REQUIRE(selectWorkers(workerSelector, 10) == expectedAgainIndexes);
}

TEST_CASE_METHOD(TestWorkerSelector,
                 "LEAST_RECENTLY_USED keeps one queue entry per credit",
                 "[WorkerSelector][testLeastRecentlyUsedCredits]")
{
    // queue worker 0 with two credits before worker 1 with one
    WorkerSelector::WorkerSelector
        workerSelector(WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED, Seed);
    addIdleWorkers(workerSelector, 2);
    workerSelector.addCredit(0, 2);
    workerSelector.addCredit(1, 1);
    const std::vector<size_t> expectedIndexes = {0, 0, 1};
    REQUIRE(selectWorkers(workerSelector, 10) == expectedIndexes);

    // queue new credit at the back
    workerSelector.addCredit(1, 1);
    workerSelector.addCredit(0, 1);
    const std::vector<size_t> expectedLaterIndexes = {1, 0};
    REQUIRE(selectWorkers(workerSelector, 10) == expectedLaterIndexes);
}

TEST_CASE_METHOD(
    TestWorkerSelector,
    "LEAST_RECENTLY_USED follows the order of the answers and ROUND_ROBIN the index order",
    "[WorkerSelector][testSlowWorker]")
{
    // give three workers one credit each under both strategies
    WorkerSelector::WorkerSelector
        leastRecentlyUsed(WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED, Seed);
    WorkerSelector::WorkerSelector roundRobin(WorkerSelector::SelectionStrategyType::ROUND_ROBIN,
                                              Seed);
    addWorkers(leastRecentlyUsed, 3, 1);
    addWorkers(roundRobin, 3, 1);
    const std::vector<size_t> firstIndexes = {0, 1, 2};
    REQUIRE(selectWorkers(leastRecentlyUsed, 10) == firstIndexes);
    REQUIRE(selectWorkers(roundRobin, 10) == firstIndexes);

    // let worker 2 answer before worker 1 (worker 0 is slow and keeps its request)
    leastRecentlyUsed.setCompleted(2);
    leastRecentlyUsed.setCompleted(1);
    roundRobin.setCompleted(2);
    roundRobin.setCompleted(1);

    // check that the idle worker goes first only under LEAST_RECENTLY_USED
    const std::vector<size_t> answerOrderIndexes = {2, 1};
    const std::vector<size_t> indexOrderIndexes = {1, 2};
    REQUIRE(selectWorkers(leastRecentlyUsed, 10) == answerOrderIndexes);
    REQUIRE(selectWorkers(roundRobin, 10) == indexOrderIndexes);

    // check that the slow worker got nothing more under either strategy
    REQUIRE(leastRecentlyUsed.getWorkerLoad(0).loadCount == static_cast<uint32_t>(1));
    REQUIRE(roundRobin.getWorkerLoad(0).loadCount == static_cast<uint32_t>(1));
}

TEST_CASE_METHOD(TestWorkerSelector,
                 "Removed worker is never selected and its credit is gone",
                 "[WorkerSelector][testRemoveWorker]")
{
    // check every strategy
    const std::vector<WorkerSelector::SelectionStrategyType> strategies
        = {WorkerSelector::SelectionStrategyType::ROUND_ROBIN,
           WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED};
    std::for_each(strategies.cbegin(),
                  strategies.cend(),
                  [](const WorkerSelector::SelectionStrategyType selectionStrategyType) {
                      // give three workers four credits each and take one
                      CAPTURE(WorkerSelector::fromSelectionStrategyType(selectionStrategyType));
                      WorkerSelector::WorkerSelector workerSelector(selectionStrategyType, Seed);
                      addWorkers(workerSelector, 3, 4);
                      size_t workerIndex = 0;
                      REQUIRE(workerSelector.select(0, workerIndex));

                      // remove worker 1 with its credit and its request in flight
                      workerSelector.removeWorker(1);
                      REQUIRE(workerSelector.getWorkerCount() == static_cast<size_t>(2));
                      REQUIRE_FALSE(workerSelector.getWorkerLoad(1).active);
                      REQUIRE(workerSelector.getWorkerLoad(1).credit == static_cast<uint32_t>(0));
                      REQUIRE(workerSelector.getWorkerLoad(1).loadCount == static_cast<uint32_t>(0));
                      const uint64_t leftCredit = workerIndex == 1 ? 8 : 7;
                      REQUIRE(workerSelector.getCredit() == leftCredit);

                      // select every credit that is left (worker 1 never comes)
                      const std::vector<size_t> selectedIndexes = selectWorkers(workerSelector, 100);
                      REQUIRE(selectedIndexes.size() == leftCredit);
                      REQUIRE(std::count(selectedIndexes.cbegin(),
                                         selectedIndexes.cend(),
                                         static_cast<size_t>(1))
                              == static_cast<std::ptrdiff_t>(0));

                      // ignore its answers and credit (the index is not used again)
                      workerSelector.setCompleted(1);
                      workerSelector.addCredit(1, 5);
                      REQUIRE(workerSelector.getCredit() == static_cast<uint64_t>(0));
                      REQUIRE(workerSelector.addWorker() == static_cast<size_t>(3));
                      REQUIRE(workerSelector.getWorkerCount() == static_cast<size_t>(3));

                      // remove it again and remove an unknown worker
                      workerSelector.removeWorker(1);
                      workerSelector.removeWorker(99);
                      REQUIRE(workerSelector.getWorkerCount() == static_cast<size_t>(3));
                  });
}

TEST_CASE_METHOD(TestWorkerSelector,
                 "Credit accounting stays balanced over a random run of every strategy",
                 "[WorkerSelector][testCreditAccounting]")
{
    // check every strategy with a run of a fixed seed
    const std::vector<WorkerSelector::SelectionStrategyType> strategies = getStrategies();
    std::for_each(strategies.cbegin(),
                  strategies.cend(),
                  [](const WorkerSelector::SelectionStrategyType selectionStrategyType) {
                      // give four workers three credits each
                      CAPTURE(WorkerSelector::fromSelectionStrategyType(selectionStrategyType));
                      static constexpr size_t workerCount = 4;
                      static constexpr uint64_t givenCredit = 12;
                      WorkerSelector::WorkerSelector workerSelector(selectionStrategyType, Seed);
                      addWorkers(workerSelector, workerCount, 3);
                      std::mt19937 generator(7);
                      uint64_t requestsInFlight = 0;
                      for (size_t step = 0; step < 2000; ++step) {
                          CAPTURE(step);
                          const size_t answeringIndex = generator() % workerCount;
                          const bool requestSent = generator() % 2 == 0;

                          // send a request with a random key
                          if (requestSent) {
                              size_t workerIndex = 0;
                              if (workerSelector.select(generator(), workerIndex)) {
                                  REQUIRE(workerIndex < workerCount);
                                  ++requestsInFlight;
                              }
                          }

                          // answer a request of a worker that has one
                          else if (workerSelector.getWorkerLoad(answeringIndex).loadCount > 0) {
                              workerSelector.setCompleted(answeringIndex);
                              --requestsInFlight;
                          }

                          // check that credit and requests in flight add up to the given credit
                          REQUIRE(workerSelector.getCredit() + requestsInFlight == givenCredit);
                      }
                  });
}
