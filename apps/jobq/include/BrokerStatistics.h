#ifndef NETCOM_BROKER_STATISTICS_H
#define NETCOM_BROKER_STATISTICS_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../../../message/include/ControlMessages.h"
#include "../include/JobqDefinitions.h"
#include "../include/JobqMessages.h"

namespace netcom::BrokerStatistics {

/*
 * Counter type of the broker.
 */
enum class CounterType : uint8_t {
    UNKNOWN = 0,          // unknown counter
    SUBMITTED = 1,        // submissions received, duplicates included
    ACCEPTED = 2,         // jobs accepted
    REJECTED = 3,         // submissions rejected
    DUPLICATED = 4,       // submissions of a job that the broker already knew
    DISPATCHED = 5,       // jobs handed to a worker, every attempt counted
    REQUEUED = 6,         // jobs that came back from a lost worker
    FINISHED = 7,         // jobs finished with a result
    FAILED = 8,           // jobs ended without a result
    DEAD_LETTERED = 9,    // jobs quarantined after their last attempt
    EXPIRED_JOBS = 10,    // jobs whose deadline passed
    EXPIRED_WORKERS = 11, // workers forgotten after their silence
    REFUSED_WORKERS = 12, // registrations refused by version, policy or service count
    MALFORMED = 13,       // messages that could not be decoded
    UNROUTABLE = 14,      // messages that could not be delivered
    RECOVERED = 15,       // jobs recovered from the journal
};

/*
 * Counter type to string.
 */
std::string_view fromCounterType(CounterType counterType);

/*
 * String to counter type.
 */
CounterType toCounterType(std::string_view counterType);

/*
 * Waiting times of one service, the newest wait sample count of them in a ring.
 */
struct WaitSamples
{
    std::vector<uint32_t> waitTimes; // waiting times in milliseconds
    size_t nextIndex = 0;            // index that the next sample overwrites once the ring is full
};

class BrokerStatistics final
{
public:
    /*
     * Counters of the broker and the waiting times from acceptance to dispatch of every service.
     * The percentiles are taken over the newest wait sample count of waits, so memory stays bounded.
     * It builds the statistics message that the broker publishes every statistics period.
     */
    explicit BrokerStatistics(std::string_view brokerName, size_t waitSampleCount);
    ~BrokerStatistics() = default;

    // delete copy constructor and copy assignment operator
    BrokerStatistics(const BrokerStatistics &) = delete;
    BrokerStatistics &operator=(const BrokerStatistics &) = delete;

    // delete move constructor and move assignment operator
    BrokerStatistics(BrokerStatistics &&) = delete;
    BrokerStatistics &operator=(BrokerStatistics &&) = delete;

public:
    /*
     * Add to a counter.
     */
    void addCount(CounterType counterType, uint64_t count);

    /*
     * Add the waiting time of a dispatched job to its service.
     */
    void addWaitTime(const std::string &service, std::chrono::milliseconds waitTime);

    /*
     * Get whether the statistics period passed since the last publication, and start the next period if so.
     */
    [[nodiscard]] bool getPublishDue(std::chrono::milliseconds currentTime);

    /*
     * Build the statistics message with the counters and the service rows, the wait percentiles filled in.
     */
    [[nodiscard]] JobqMessages::StatisticsMessage getStatisticsMessage(
        JobqDefinitions::PairStateType pairStateType,
        bool draining,
        const std::vector<JobqMessages::ServiceStatistic> &serviceStatistics) const;

public:
    /*
     * Get the value of a counter.
     */
    [[nodiscard]] uint64_t getCount(CounterType counterType) const;

    /*
     * Get a percentile of the waiting times of a service by nearest rank, zero without samples.
     */
    [[nodiscard]] std::chrono::milliseconds getWaitPercentile(const std::string &service,
                                                              uint32_t percentile) const;

    /*
     * Get every counter as named counters for the control endpoint and the statistics message.
     */
    [[nodiscard]] std::vector<ControlMessages::ControlStatistic> getControlStatistics() const;

    /*
     * Get the name of the broker.
     */
    [[nodiscard]] std::string getBrokerName() const;

private:
    const std::string brokerName;                   // name of the broker
    const size_t waitSampleCount;                   // waiting times kept per service
    std::map<CounterType, uint64_t> counts;         // value of every counter
    std::map<std::string, WaitSamples> waitSamples; // waiting times of every service
    std::chrono::milliseconds lastPublishTime;      // steady time of the last publication
    bool published;                                 // a publication happened
    uint64_t sampleCounter;                         // waiting times added
    std::map<std::string, uint64_t> sampleNumbers;  // newest sample number of every service
};

} // namespace netcom::BrokerStatistics

#endif // NETCOM_BROKER_STATISTICS_H
