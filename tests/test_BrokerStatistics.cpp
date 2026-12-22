#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/jobq/include/BrokerStatistics.h"
#include "../apps/jobq/include/JobqSettings.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestBrokerStatistics
{
public:
    /*
     * Broker statistics test fixture.
     */
    TestBrokerStatistics()
        : brokerStatistics(nullptr)
    {
        // a ring of ten samples keeps the numbers of the tests small
        this->brokerStatistics.reset(
            new BrokerStatistics::BrokerStatistics("stat-broker", sampleCount));
    }
    ~TestBrokerStatistics() = default;

    // delete copy and move operators
    TestBrokerStatistics(const TestBrokerStatistics &other) = delete;
    TestBrokerStatistics &operator=(const TestBrokerStatistics &other) = delete;
    TestBrokerStatistics(TestBrokerStatistics &&other) noexcept = delete;
    TestBrokerStatistics &operator=(TestBrokerStatistics &&other) noexcept = delete;

protected:
    /*
     * Add the waits 1 to count milliseconds to a service.
     */
    void addWaits(const std::string &service, const int64_t count)
    {
        // one sample per millisecond value
        for (int64_t wait = 1; wait <= count; ++wait) {
            this->brokerStatistics->addWaitTime(service, std::chrono::milliseconds(wait));
        }
    }

    /*
     * Get the value of a named control statistic, or -1 when it is missing.
     */
    [[nodiscard]] int64_t getControlValue(const std::string &name) const
    {
        // look through the list
        const std::vector<ControlMessages::ControlStatistic> controlStatistics
            = this->brokerStatistics->getControlStatistics();
        const std::vector<ControlMessages::ControlStatistic>::const_iterator iterator
            = std::find_if(controlStatistics.cbegin(),
                           controlStatistics.cend(),
                           [&name](const ControlMessages::ControlStatistic &controlStatistic) {
                               return controlStatistic.name == name;
                           });
        if (iterator == controlStatistics.cend()) {
            return -1;
        }
        return static_cast<int64_t>(iterator->value);
    }

protected:
    static constexpr size_t sampleCount = 10; // size of the wait ring of the fixture

    std::unique_ptr<BrokerStatistics::BrokerStatistics> brokerStatistics; // statistics under test
};

TEST_CASE_METHOD(TestBrokerStatistics,
                 "Counters start at zero and add up",
                 "[BrokerStatistics][testCounters]")
{
    // nothing counted yet
    REQUIRE(brokerStatistics->getCount(BrokerStatistics::CounterType::SUBMITTED)
            == static_cast<uint64_t>(0));
    REQUIRE(brokerStatistics->getCount(BrokerStatistics::CounterType::RECOVERED)
            == static_cast<uint64_t>(0));
    REQUIRE(brokerStatistics->getBrokerName() == "stat-broker");

    // a count adds to its own counter only
    brokerStatistics->addCount(BrokerStatistics::CounterType::SUBMITTED, 1);
    brokerStatistics->addCount(BrokerStatistics::CounterType::SUBMITTED, 4);
    brokerStatistics->addCount(BrokerStatistics::CounterType::ACCEPTED, 2);
    REQUIRE(brokerStatistics->getCount(BrokerStatistics::CounterType::SUBMITTED)
            == static_cast<uint64_t>(5));
    REQUIRE(brokerStatistics->getCount(BrokerStatistics::CounterType::ACCEPTED)
            == static_cast<uint64_t>(2));
    REQUIRE(brokerStatistics->getCount(BrokerStatistics::CounterType::REJECTED)
            == static_cast<uint64_t>(0));

    // a count of zero changes nothing
    brokerStatistics->addCount(BrokerStatistics::CounterType::REJECTED, 0);
    REQUIRE(brokerStatistics->getCount(BrokerStatistics::CounterType::REJECTED)
            == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "The unknown counter counts nothing",
                 "[BrokerStatistics][testUnknownCounter]")
{
    // the unknown type is ignored and stays at zero
    brokerStatistics->addCount(BrokerStatistics::CounterType::UNKNOWN, 7);
    REQUIRE(brokerStatistics->getCount(BrokerStatistics::CounterType::UNKNOWN)
            == static_cast<uint64_t>(0));
    REQUIRE(getControlValue("unknown") == -1);
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "Every counter has a name that converts both ways",
                 "[BrokerStatistics][testCounterNames]")
{
    // names of the fifteen counters in the order of their numbers
    const std::vector<std::pair<BrokerStatistics::CounterType, std::string>> counters = {
        {BrokerStatistics::CounterType::SUBMITTED, "SUBMITTED"},
        {BrokerStatistics::CounterType::ACCEPTED, "ACCEPTED"},
        {BrokerStatistics::CounterType::REJECTED, "REJECTED"},
        {BrokerStatistics::CounterType::DUPLICATED, "DUPLICATED"},
        {BrokerStatistics::CounterType::DISPATCHED, "DISPATCHED"},
        {BrokerStatistics::CounterType::REQUEUED, "REQUEUED"},
        {BrokerStatistics::CounterType::FINISHED, "FINISHED"},
        {BrokerStatistics::CounterType::FAILED, "FAILED"},
        {BrokerStatistics::CounterType::DEAD_LETTERED, "DEAD_LETTERED"},
        {BrokerStatistics::CounterType::EXPIRED_JOBS, "EXPIRED_JOBS"},
        {BrokerStatistics::CounterType::EXPIRED_WORKERS, "EXPIRED_WORKERS"},
        {BrokerStatistics::CounterType::REFUSED_WORKERS, "REFUSED_WORKERS"},
        {BrokerStatistics::CounterType::MALFORMED, "MALFORMED"},
        {BrokerStatistics::CounterType::UNROUTABLE, "UNROUTABLE"},
        {BrokerStatistics::CounterType::RECOVERED, "RECOVERED"},
    };
    std::for_each(counters.cbegin(),
                  counters.cend(),
                  [](const std::pair<BrokerStatistics::CounterType, std::string> &counter) {
                      CAPTURE(counter.second);
                      REQUIRE(std::string(BrokerStatistics::fromCounterType(counter.first))
                              == counter.second);
                      REQUIRE(BrokerStatistics::toCounterType(counter.second) == counter.first);
                  });

    // an unknown number or text gives the unknown counter
    REQUIRE(std::string(BrokerStatistics::fromCounterType(BrokerStatistics::CounterType::UNKNOWN))
            == "UNKNOWN");
    REQUIRE(std::string(
                BrokerStatistics::fromCounterType(static_cast<BrokerStatistics::CounterType>(99)))
            == "UNKNOWN");
    REQUIRE(BrokerStatistics::toCounterType("") == BrokerStatistics::CounterType::UNKNOWN);
    REQUIRE(BrokerStatistics::toCounterType("submitted") == BrokerStatistics::CounterType::UNKNOWN);
    REQUIRE(BrokerStatistics::toCounterType("NOPE") == BrokerStatistics::CounterType::UNKNOWN);
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "Control statistics list all counters in lower case with their values",
                 "[BrokerStatistics][testControlStatistics]")
{
    // three counters changed
    brokerStatistics->addCount(BrokerStatistics::CounterType::DEAD_LETTERED, 3);
    brokerStatistics->addCount(BrokerStatistics::CounterType::UNROUTABLE, 9);
    brokerStatistics->addCount(BrokerStatistics::CounterType::RECOVERED, 1);

    // fifteen entries, names in lower case and the values of the counters
    const std::vector<ControlMessages::ControlStatistic> controlStatistics
        = brokerStatistics->getControlStatistics();
    REQUIRE(controlStatistics.size() == static_cast<size_t>(15));
    REQUIRE(controlStatistics.front().name == "submitted");
    REQUIRE(controlStatistics.back().name == "recovered");
    REQUIRE(getControlValue("dead_lettered") == 3);
    REQUIRE(getControlValue("unroutable") == 9);
    REQUIRE(getControlValue("recovered") == 1);
    REQUIRE(getControlValue("expired_workers") == 0);
    REQUIRE(getControlValue("DEAD_LETTERED") == -1);
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "A service without samples has zero percentiles",
                 "[BrokerStatistics][testNoSamples]")
{
    // unknown service
    REQUIRE(brokerStatistics->getWaitPercentile("none", 50) == 0ms);
    REQUIRE(brokerStatistics->getWaitPercentile("none", 99) == 0ms);
    REQUIRE(brokerStatistics->getWaitPercentile("", 0) == 0ms);
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "A single sample is every percentile",
                 "[BrokerStatistics][testOneSample]")
{
    // one wait
    brokerStatistics->addWaitTime("one", 42ms);
    REQUIRE(brokerStatistics->getWaitPercentile("one", 0) == 42ms);
    REQUIRE(brokerStatistics->getWaitPercentile("one", 50) == 42ms);
    REQUIRE(brokerStatistics->getWaitPercentile("one", 99) == 42ms);
    REQUIRE(brokerStatistics->getWaitPercentile("one", 100) == 42ms);
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "Percentiles use the nearest rank of the sorted samples",
                 "[BrokerStatistics][testPercentiles]")
{
    // the waits 1 to 10 milliseconds in a scrambled order
    const std::vector<int64_t> waits = {7, 3, 10, 1, 5, 9, 2, 8, 4, 6};
    std::for_each(waits.cbegin(), waits.cend(), [this](const int64_t wait) {
        brokerStatistics->addWaitTime("sorted", std::chrono::milliseconds(wait));
    });

    // rank = ceil(p * n / 100), the sample at that rank
    REQUIRE(brokerStatistics->getWaitPercentile("sorted", 50) == 5ms);
    REQUIRE(brokerStatistics->getWaitPercentile("sorted", 90) == 9ms);
    REQUIRE(brokerStatistics->getWaitPercentile("sorted", 91) == 10ms);
    REQUIRE(brokerStatistics->getWaitPercentile("sorted", 99) == 10ms);
    REQUIRE(brokerStatistics->getWaitPercentile("sorted", 100) == 10ms);
    REQUIRE(brokerStatistics->getWaitPercentile("sorted", 10) == 1ms);
    REQUIRE(brokerStatistics->getWaitPercentile("sorted", 0) == 1ms);

    // a percentile above 100 is the maximum
    REQUIRE(brokerStatistics->getWaitPercentile("sorted", 1000) == 10ms);
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "Services keep separate samples",
                 "[BrokerStatistics][testServicesSeparate]")
{
    // two services with different waits
    brokerStatistics->addWaitTime("fast", 1ms);
    brokerStatistics->addWaitTime("fast", 2ms);
    brokerStatistics->addWaitTime("slow", 1000ms);
    REQUIRE(brokerStatistics->getWaitPercentile("fast", 99) == 2ms);
    REQUIRE(brokerStatistics->getWaitPercentile("slow", 50) == 1000ms);
    REQUIRE(brokerStatistics->getWaitPercentile("other", 50) == 0ms);
}

TEST_CASE_METHOD(
    TestBrokerStatistics,
    "Twice the maximum service count keep their waits and a new one replaces the oldest",
    "[BrokerStatistics][testSampledServiceLimit]")
{
    // every place is taken by a service with one wait, the first one samples again
    static constexpr size_t sampledServiceCount = 2 * JobqSettings::MAXIMUM_SERVICE_COUNT;
    for (size_t index = 0; index < sampledServiceCount; ++index) {
        brokerStatistics->addWaitTime("service-" + std::to_string(index), 7ms);
    }
    brokerStatistics->addWaitTime("service-0", 9ms);

    // a new service takes the place of the service that was sampled longest ago
    brokerStatistics->addWaitTime("service-new", 3ms);

    // check the replaced and the kept services
    REQUIRE(brokerStatistics->getWaitPercentile("service-1", 100) == 0ms);
    REQUIRE(brokerStatistics->getWaitPercentile("service-0", 100) == 9ms);
    REQUIRE(brokerStatistics->getWaitPercentile("service-2", 100) == 7ms);
    REQUIRE(brokerStatistics->getWaitPercentile("service-" + std::to_string(sampledServiceCount - 1),
                                                100)
            == 7ms);
    REQUIRE(brokerStatistics->getWaitPercentile("service-new", 100) == 3ms);

    // a known service adds a wait without replacing another one
    brokerStatistics->addWaitTime("service-2", 8ms);
    REQUIRE(brokerStatistics->getWaitPercentile("service-3", 100) == 7ms);
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "The ring forgets the oldest samples when it is full",
                 "[BrokerStatistics][testRingOverwrite]")
{
    // ten samples fill the ring, the maximum is 10
    addWaits("ring", static_cast<int64_t>(sampleCount));
    REQUIRE(brokerStatistics->getWaitPercentile("ring", 100) == 10ms);
    REQUIRE(brokerStatistics->getWaitPercentile("ring", 10) == 1ms);

    // one big sample overwrites the oldest, which is 1 millisecond
    brokerStatistics->addWaitTime("ring", 500ms);
    REQUIRE(brokerStatistics->getWaitPercentile("ring", 100) == 500ms);
    REQUIRE(brokerStatistics->getWaitPercentile("ring", 10) == 2ms);

    // nine more overwrite 2 to 10 and the ring holds ten samples again
    for (int64_t index = 0; index < 9; ++index) {
        brokerStatistics->addWaitTime("ring", 100ms);
    }
    REQUIRE(brokerStatistics->getWaitPercentile("ring", 10) == 100ms);
    REQUIRE(brokerStatistics->getWaitPercentile("ring", 100) == 500ms);

    // the next overwrite takes the 500 millisecond sample out
    brokerStatistics->addWaitTime("ring", 100ms);
    REQUIRE(brokerStatistics->getWaitPercentile("ring", 100) == 100ms);
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "The ring wraps around many times without growing",
                 "[BrokerStatistics][testRingWrap]")
{
    // 25 ascending samples through a ring of ten leave 16 to 25
    addWaits("wrap", 25);
    REQUIRE(brokerStatistics->getWaitPercentile("wrap", 0) == 16ms);
    REQUIRE(brokerStatistics->getWaitPercentile("wrap", 100) == 25ms);
    REQUIRE(brokerStatistics->getWaitPercentile("wrap", 50) == 20ms);
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "A ring of one sample keeps the newest wait",
                 "[BrokerStatistics][testRingOfOne]")
{
    // every sample overwrites the one before
    BrokerStatistics::BrokerStatistics ringStatistics("ring-one", 1);
    ringStatistics.addWaitTime("svc", 5ms);
    ringStatistics.addWaitTime("svc", 9ms);
    ringStatistics.addWaitTime("svc", 3ms);

    // check the newest sample
    REQUIRE(ringStatistics.getWaitPercentile("svc", 0) == 3ms);
    REQUIRE(ringStatistics.getWaitPercentile("svc", 100) == 3ms);
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "A ring of no samples stores nothing",
                 "[BrokerStatistics][testRingOfZero]")
{
    // the wait is dropped
    BrokerStatistics::BrokerStatistics ringStatistics("ring-zero", 0);
    ringStatistics.addWaitTime("svc", 5ms);
    REQUIRE(ringStatistics.getWaitPercentile("svc", 50) == 0ms);
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "A negative wait counts as zero and a huge wait is clamped",
                 "[BrokerStatistics][testWaitClamp]")
{
    // a clock that stepped back gives a negative wait
    brokerStatistics->addWaitTime("clamp", -5ms);
    REQUIRE(brokerStatistics->getWaitPercentile("clamp", 100) == 0ms);

    // a wait above 32 bits is cut to the largest sample
    static constexpr int64_t largestSample = std::numeric_limits<uint32_t>::max();
    brokerStatistics->addWaitTime("clamp", std::chrono::milliseconds(largestSample * 4));
    REQUIRE(brokerStatistics->getWaitPercentile("clamp", 100)
            == std::chrono::milliseconds(largestSample));
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "The first publication is due at once and then every period",
                 "[BrokerStatistics][testPublishDue]")
{
    // the first call is due at any time
    const std::chrono::milliseconds start = 123456ms;
    REQUIRE(brokerStatistics->getPublishDue(start));

    // nothing is due before the period ends
    REQUIRE_FALSE(brokerStatistics->getPublishDue(start));
    REQUIRE_FALSE(brokerStatistics->getPublishDue(start + 1ms));
    REQUIRE_FALSE(
        brokerStatistics->getPublishDue(start + JobqSettings::STATISTICS_PERIOD_MSEC - 1ms));

    // the end of the period is due once
    REQUIRE(brokerStatistics->getPublishDue(start + JobqSettings::STATISTICS_PERIOD_MSEC));
    REQUIRE_FALSE(brokerStatistics->getPublishDue(start + JobqSettings::STATISTICS_PERIOD_MSEC));
    REQUIRE_FALSE(
        brokerStatistics->getPublishDue(start + JobqSettings::STATISTICS_PERIOD_MSEC * 2 - 1ms));
    REQUIRE(brokerStatistics->getPublishDue(start + JobqSettings::STATISTICS_PERIOD_MSEC * 2));
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "A late call is due once and starts the next period at that call",
                 "[BrokerStatistics][testPublishLate]")
{
    // the first publication, then a call ten periods later
    REQUIRE(brokerStatistics->getPublishDue(0ms));
    const std::chrono::milliseconds late = JobqSettings::STATISTICS_PERIOD_MSEC * 10;
    REQUIRE(brokerStatistics->getPublishDue(late));

    // missed periods are not caught up
    REQUIRE_FALSE(brokerStatistics->getPublishDue(late));
    REQUIRE_FALSE(
        brokerStatistics->getPublishDue(late + JobqSettings::STATISTICS_PERIOD_MSEC - 1ms));
    REQUIRE(brokerStatistics->getPublishDue(late + JobqSettings::STATISTICS_PERIOD_MSEC));
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "The statistics message carries the state, the counters and the service rows",
                 "[BrokerStatistics][testStatisticsMessage]")
{
    // counters and waits of two services
    brokerStatistics->addCount(BrokerStatistics::CounterType::ACCEPTED, 12);
    addWaits("alpha", 10);
    brokerStatistics->addWaitTime("beta", 77ms);
    std::vector<JobqMessages::ServiceStatistic> rows(3);
    rows.at(0).service = "alpha";
    rows.at(0).queuedCount = 4;
    rows.at(0).runningCount = 2;
    rows.at(0).workerCount = 3;
    rows.at(0).deadLetterCount = 1;
    rows.at(1).service = "beta";
    rows.at(2).service = "gamma";

    // the broker fills the percentiles of every row
    const JobqMessages::StatisticsMessage statisticsMessage
        = brokerStatistics->getStatisticsMessage(JobqDefinitions::PairStateType::BACKUP, true, rows);
    REQUIRE(statisticsMessage.getValid());
    REQUIRE(statisticsMessage.getBrokerName() == "stat-broker");
    REQUIRE(statisticsMessage.getPairStateType() == JobqDefinitions::PairStateType::BACKUP);
    REQUIRE(statisticsMessage.getDraining());
    REQUIRE(statisticsMessage.getControlStatistics().size() == static_cast<size_t>(15));
    REQUIRE(statisticsMessage.getServiceStatistics().size() == static_cast<size_t>(3));
    const JobqMessages::ServiceStatistic &alpha = statisticsMessage.getServiceStatistics().at(0);
    REQUIRE(alpha.service == "alpha");
    REQUIRE(alpha.queuedCount == static_cast<uint64_t>(4));
    REQUIRE(alpha.runningCount == static_cast<uint64_t>(2));
    REQUIRE(alpha.workerCount == static_cast<uint64_t>(3));
    REQUIRE(alpha.deadLetterCount == static_cast<uint64_t>(1));
    REQUIRE(alpha.medianWaitTime == 5ms);
    REQUIRE(alpha.tailWaitTime == 10ms);
    REQUIRE(statisticsMessage.getServiceStatistics().at(1).medianWaitTime == 77ms);
    REQUIRE(statisticsMessage.getServiceStatistics().at(2).medianWaitTime == 0ms);
    REQUIRE(statisticsMessage.getServiceStatistics().at(2).tailWaitTime == 0ms);

    // the encoded message decodes to the same content
    const JobqMessages::StatisticsMessage readMessage(statisticsMessage.getBytes().data(),
                                                      statisticsMessage.getBytes().size());
    REQUIRE(readMessage.getValid());
    REQUIRE(readMessage.getServiceStatistics().at(0).tailWaitTime == 10ms);
    REQUIRE(readMessage.getControlStatistics().size() == static_cast<size_t>(15));
}

TEST_CASE_METHOD(TestBrokerStatistics,
                 "A statistics message of no services is valid",
                 "[BrokerStatistics][testEmptyMessage]")
{
    // no rows at all
    const JobqMessages::StatisticsMessage statisticsMessage
        = brokerStatistics->getStatisticsMessage(JobqDefinitions::PairStateType::ACTIVE,
                                                 false,
                                                 std::vector<JobqMessages::ServiceStatistic>());
    REQUIRE(statisticsMessage.getValid());
    REQUIRE_FALSE(statisticsMessage.getDraining());
    REQUIRE(statisticsMessage.getServiceStatistics().empty());
    REQUIRE(statisticsMessage.getPairStateType() == JobqDefinitions::PairStateType::ACTIVE);
}
