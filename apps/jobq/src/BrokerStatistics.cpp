#include "../include/BrokerStatistics.h"

#include <algorithm>
#include <iterator>
#include <limits>
#include <utility>

#include "../include/JobqSettings.h"

namespace netcom::BrokerStatistics {

namespace {

/*
 * Get the counter types in the order of their numbers.
 */
[[nodiscard]] std::vector<CounterType> getCounterTypes()
{
    // expose the counters in their order
    return {CounterType::SUBMITTED,
            CounterType::ACCEPTED,
            CounterType::REJECTED,
            CounterType::DUPLICATED,
            CounterType::DISPATCHED,
            CounterType::REQUEUED,
            CounterType::FINISHED,
            CounterType::FAILED,
            CounterType::DEAD_LETTERED,
            CounterType::EXPIRED_JOBS,
            CounterType::EXPIRED_WORKERS,
            CounterType::REFUSED_WORKERS,
            CounterType::MALFORMED,
            CounterType::UNROUTABLE,
            CounterType::RECOVERED};
}

/*
 * Get the text in lower case, the name of a counter on the wire.
 */
[[nodiscard]] std::string getLowerText(const std::string_view text)
{
    // convert the capitals of ASCII
    static constexpr char firstCapital = 'A';
    static constexpr char lastCapital = 'Z';
    static constexpr char caseOffset = 'a' - 'A';
    std::string lowerText(text);
    std::transform(lowerText.cbegin(), lowerText.cend(), lowerText.begin(), [](const char character) {
        const bool capital = character >= firstCapital && character <= lastCapital;
        return capital ? static_cast<char>(character + caseOffset) : character;
    });
    return lowerText;
}

} // namespace

std::string_view fromCounterType(const CounterType counterType)
{
    switch (counterType) {
    case CounterType::SUBMITTED: {
        return {"SUBMITTED"};
    }
    case CounterType::ACCEPTED: {
        return {"ACCEPTED"};
    }
    case CounterType::REJECTED: {
        return {"REJECTED"};
    }
    case CounterType::DUPLICATED: {
        return {"DUPLICATED"};
    }
    case CounterType::DISPATCHED: {
        return {"DISPATCHED"};
    }
    case CounterType::REQUEUED: {
        return {"REQUEUED"};
    }
    case CounterType::FINISHED: {
        return {"FINISHED"};
    }
    case CounterType::FAILED: {
        return {"FAILED"};
    }
    case CounterType::DEAD_LETTERED: {
        return {"DEAD_LETTERED"};
    }
    case CounterType::EXPIRED_JOBS: {
        return {"EXPIRED_JOBS"};
    }
    case CounterType::EXPIRED_WORKERS: {
        return {"EXPIRED_WORKERS"};
    }
    case CounterType::REFUSED_WORKERS: {
        return {"REFUSED_WORKERS"};
    }
    case CounterType::MALFORMED: {
        return {"MALFORMED"};
    }
    case CounterType::UNROUTABLE: {
        return {"UNROUTABLE"};
    }
    case CounterType::RECOVERED: {
        return {"RECOVERED"};
    }
    case CounterType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

CounterType toCounterType(const std::string_view counterType)
{
    if (counterType == std::string_view("SUBMITTED")) {
        return CounterType::SUBMITTED;
    }
    if (counterType == std::string_view("ACCEPTED")) {
        return CounterType::ACCEPTED;
    }
    if (counterType == std::string_view("REJECTED")) {
        return CounterType::REJECTED;
    }
    if (counterType == std::string_view("DUPLICATED")) {
        return CounterType::DUPLICATED;
    }
    if (counterType == std::string_view("DISPATCHED")) {
        return CounterType::DISPATCHED;
    }
    if (counterType == std::string_view("REQUEUED")) {
        return CounterType::REQUEUED;
    }
    if (counterType == std::string_view("FINISHED")) {
        return CounterType::FINISHED;
    }
    if (counterType == std::string_view("FAILED")) {
        return CounterType::FAILED;
    }
    if (counterType == std::string_view("DEAD_LETTERED")) {
        return CounterType::DEAD_LETTERED;
    }
    if (counterType == std::string_view("EXPIRED_JOBS")) {
        return CounterType::EXPIRED_JOBS;
    }
    if (counterType == std::string_view("EXPIRED_WORKERS")) {
        return CounterType::EXPIRED_WORKERS;
    }
    if (counterType == std::string_view("REFUSED_WORKERS")) {
        return CounterType::REFUSED_WORKERS;
    }
    if (counterType == std::string_view("MALFORMED")) {
        return CounterType::MALFORMED;
    }
    if (counterType == std::string_view("UNROUTABLE")) {
        return CounterType::UNROUTABLE;
    }
    if (counterType == std::string_view("RECOVERED")) {
        return CounterType::RECOVERED;
    }
    return CounterType::UNKNOWN;
}

BrokerStatistics::BrokerStatistics(const std::string_view brokerName, const size_t waitSampleCount)
    : brokerName(brokerName)
    , waitSampleCount(waitSampleCount)
    , counts()
    , waitSamples()
    , lastPublishTime(std::chrono::milliseconds::zero())
    , published(false)
    , sampleCounter(0)
    , sampleNumbers()
{}

void BrokerStatistics::addCount(const CounterType counterType, const uint64_t count)
{
    // counter must be a known one
    if (counterType == CounterType::UNKNOWN) {
        return;
    }

    // add to the counter, a new one starts at zero
    this->counts[counterType] += count;
}

void BrokerStatistics::addWaitTime(const std::string &service,
                                   const std::chrono::milliseconds waitTime)
{
    // ring must hold at least one sample
    if (this->waitSampleCount == 0) {
        return;
    }

    // a wait below zero counts as zero, the sample is in milliseconds
    const int64_t waitCount = std::max<int64_t>(waitTime.count(), 0);
    const uint32_t waitSample = static_cast<uint32_t>(
        std::min<int64_t>(waitCount, static_cast<int64_t>(std::numeric_limits<uint32_t>::max())));

    // a new service takes the place of the service that was sampled longest ago when the rings are full
    static constexpr size_t maximumSampledServiceCount = 2 * JobqSettings::MAXIMUM_SERVICE_COUNT;
    ++this->sampleCounter;
    if (this->waitSamples.count(service) == 0
        && this->waitSamples.size() >= maximumSampledServiceCount) {
        const std::map<std::string, uint64_t>::const_iterator oldest
            = std::min_element(this->sampleNumbers.cbegin(),
                               this->sampleNumbers.cend(),
                               [](const std::pair<const std::string, uint64_t> &first,
                                  const std::pair<const std::string, uint64_t> &second) {
                                   return first.second < second.second;
                               });
        if (oldest != this->sampleNumbers.cend()) {
            this->waitSamples.erase(oldest->first);
            this->sampleNumbers.erase(oldest);
        }
    }
    this->sampleNumbers[service] = this->sampleCounter;

    // fill the ring until it is full
    WaitSamples &currentSamples = this->waitSamples[service];
    if (currentSamples.waitTimes.size() < this->waitSampleCount) {
        currentSamples.waitTimes.push_back(waitSample);
        return;
    }

    // overwrite the oldest sample of a full ring
    currentSamples.waitTimes.at(currentSamples.nextIndex) = waitSample;
    currentSamples.nextIndex = (currentSamples.nextIndex + 1) % this->waitSampleCount;
}

bool BrokerStatistics::getPublishDue(const std::chrono::milliseconds currentTime)
{
    // the first call is due at once
    if (!this->published) {
        this->published = true;
        this->lastPublishTime = currentTime;
        return true;
    }

    // period must have passed since the last publication
    if (currentTime - this->lastPublishTime < JobqSettings::STATISTICS_PERIOD_MSEC) {
        return false;
    }

    // start the next period
    this->lastPublishTime = currentTime;
    return true;
}

JobqMessages::StatisticsMessage BrokerStatistics::getStatisticsMessage(
    const JobqDefinitions::PairStateType pairStateType,
    const bool draining,
    const std::vector<JobqMessages::ServiceStatistic> &serviceStatistics) const
{
    // the median and the tail of the waiting times
    static constexpr uint32_t medianPercentile = 50;
    static constexpr uint32_t tailPercentile = 99;

    // fill the percentiles of every service row
    std::vector<JobqMessages::ServiceStatistic> rows = serviceStatistics;
    std::for_each(rows.begin(), rows.end(), [this](JobqMessages::ServiceStatistic &serviceStatistic) {
        // the percentiles come from the samples of the service
        serviceStatistic.medianWaitTime = this->getWaitPercentile(serviceStatistic.service,
                                                                  medianPercentile);
        serviceStatistic.tailWaitTime = this->getWaitPercentile(serviceStatistic.service,
                                                                tailPercentile);
    });

    // expose the message
    return JobqMessages::StatisticsMessage(this->brokerName,
                                           pairStateType,
                                           draining,
                                           this->getControlStatistics(),
                                           rows);
}

uint64_t BrokerStatistics::getCount(const CounterType counterType) const
{
    // a counter that never counted is zero
    const std::map<CounterType, uint64_t>::const_iterator iterator = this->counts.find(counterType);
    if (iterator == this->counts.cend()) {
        return 0;
    }

    // expose the value
    return iterator->second;
}

std::chrono::milliseconds BrokerStatistics::getWaitPercentile(const std::string &service,
                                                              const uint32_t percentile) const
{
    // service must have samples
    const std::map<std::string, WaitSamples>::const_iterator iterator = this->waitSamples.find(
        service);
    if (iterator == this->waitSamples.cend() || iterator->second.waitTimes.empty()) {
        return std::chrono::milliseconds::zero();
    }

    // sort a copy of the samples
    std::vector<uint32_t> sortedTimes = iterator->second.waitTimes;
    std::sort(sortedTimes.begin(), sortedTimes.end());

    // nearest rank: the smallest sample with at least the percentile of the samples at or below it
    static constexpr uint64_t percentCount = 100;
    const uint64_t sampleCount = sortedTimes.size();
    const uint64_t cappedPercentile = std::min<uint64_t>(percentile, percentCount);
    const uint64_t rank = (cappedPercentile * sampleCount + percentCount - 1) / percentCount;
    const size_t index = rank == 0 ? 0 : static_cast<size_t>(rank - 1);

    // expose the sample of the rank
    return std::chrono::milliseconds(sortedTimes.at(index));
}

std::vector<ControlMessages::ControlStatistic> BrokerStatistics::getControlStatistics() const
{
    // one named counter per counter type
    std::vector<ControlMessages::ControlStatistic> controlStatistics;
    const std::vector<CounterType> counterTypes = getCounterTypes();
    std::for_each(counterTypes.cbegin(),
                  counterTypes.cend(),
                  [this, &controlStatistics](const CounterType &counterType) {
                      // the name is the lower case text of the type
                      ControlMessages::ControlStatistic controlStatistic;
                      controlStatistic.name = getLowerText(fromCounterType(counterType));
                      controlStatistic.value = this->getCount(counterType);
                      controlStatistics.push_back(controlStatistic);
                  });

    // expose the counters
    return controlStatistics;
}

std::string BrokerStatistics::getBrokerName() const
{
    // expose the name of the broker
    return this->brokerName;
}

} // namespace netcom::BrokerStatistics
