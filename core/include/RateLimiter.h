#ifndef NETCOM_RATE_LIMITER_H
#define NETCOM_RATE_LIMITER_H

#include <chrono>
#include <cstddef>

namespace netcom::RateLimiter {

class RateLimiter final
{
public:
    /*
     * Token bucket that allows a burst of the capacity and one more action per refill period.
     * The bucket starts full at the time of its first check.
     */
    explicit RateLimiter(size_t capacity, std::chrono::milliseconds refillPeriod);
    ~RateLimiter();

    // delete copy constructor and copy assignment operator
    RateLimiter(const RateLimiter &) = delete;
    RateLimiter &operator=(const RateLimiter &) = delete;

    // delete move constructor and move assignment operator
    RateLimiter(RateLimiter &&) = delete;
    RateLimiter &operator=(RateLimiter &&) = delete;

public:
    /*
     * Get whether an action is allowed at the steady time, which takes one token when it is.
     */
    [[nodiscard]] bool getAllowed(std::chrono::milliseconds currentTime);

    /*
     * Get the tokens left after the last check.
     */
    [[nodiscard]] size_t getTokenCount() const;

    /*
     * Get the tokens of a full bucket.
     */
    [[nodiscard]] size_t getCapacity() const;

    /*
     * Get the time that adds one token in milliseconds.
     */
    [[nodiscard]] std::chrono::milliseconds getRefillPeriod() const;

private:
    /*
     * Add the tokens of the refill periods that passed until the steady time.
     */
    void refill(std::chrono::milliseconds currentTime);

private:
    const size_t capacity;                        // tokens of a full bucket
    const std::chrono::milliseconds refillPeriod; // time that adds one token in milliseconds
    size_t tokenCount;                            // tokens left in the bucket
    std::chrono::milliseconds refillTime; // steady time of the last added token in milliseconds
    bool started;                         // whether the bucket has seen its first check
};

} // namespace netcom::RateLimiter

#endif // NETCOM_RATE_LIMITER_H
