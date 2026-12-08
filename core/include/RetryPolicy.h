#ifndef NETCOM_RETRY_POLICY_H
#define NETCOM_RETRY_POLICY_H

#include <chrono>
#include <cstdint>
#include <random>

namespace netcom::RetryPolicy {

class RetryPolicy final
{
public:
    /*
     * Bounded retries of a request with an exponential backoff and full jitter between the attempts.
     * The jitter comes from a generator of the seed, so the same seed gives the same delays on every platform.
     * The delays and the retry count come from Settings or from the arguments.
     */
    explicit RetryPolicy(uint32_t seed);
    explicit RetryPolicy(uint32_t seed,
                         std::chrono::milliseconds baseDelay,
                         std::chrono::milliseconds maximumDelay,
                         uint32_t maximumRetryCount);
    ~RetryPolicy();

    // delete copy constructor and copy assignment operator
    RetryPolicy(const RetryPolicy &) = delete;
    RetryPolicy &operator=(const RetryPolicy &) = delete;

    // delete move constructor and move assignment operator
    RetryPolicy(RetryPolicy &&) = delete;
    RetryPolicy &operator=(RetryPolicy &&) = delete;

public:
    /*
     * Get the delay before the attempt that follows a failed attempt, the first attempt is attempt 0.
     * The delay is drawn evenly from zero up to the maximum delay of the failed attempt.
     */
    [[nodiscard]] std::chrono::milliseconds getDelay(uint32_t attempt);

    /*
     * Get the maximum delay after a failed attempt, the base delay doubled per attempt up to the maximum delay.
     */
    [[nodiscard]] std::chrono::milliseconds getMaximumDelay(uint32_t attempt) const;

    /*
     * Get whether no retry is left after a failed attempt.
     */
    [[nodiscard]] bool getExhausted(uint32_t attempt) const;

    /*
     * Get the delay ceiling of the first retry.
     */
    [[nodiscard]] std::chrono::milliseconds getBaseDelay() const;

    /*
     * Get the highest delay ceiling of a retry.
     */
    [[nodiscard]] std::chrono::milliseconds getMaximumDelay() const;

    /*
     * Get the retries after the first attempt.
     */
    [[nodiscard]] uint32_t getMaximumRetryCount() const;

private:
    const std::chrono::milliseconds baseDelay;    // delay ceiling of the first retry
    const std::chrono::milliseconds maximumDelay; // highest delay ceiling of a retry
    const uint32_t maximumRetryCount;             // retries after the first attempt
    std::mt19937 generator;                       // jitter generator of the seed
};

} // namespace netcom::RetryPolicy

#endif // NETCOM_RETRY_POLICY_H
