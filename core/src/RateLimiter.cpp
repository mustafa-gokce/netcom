#include "../include/RateLimiter.h"

#include <algorithm>
#include <cstdint>
#include <string>

#include "../include/Utils.h"

namespace netcom::RateLimiter {

RateLimiter::RateLimiter(const size_t capacity, const std::chrono::milliseconds refillPeriod)
    : capacity(std::max(capacity, static_cast<size_t>(1)))
    , refillPeriod(std::max(refillPeriod, std::chrono::milliseconds(1)))
    , tokenCount(this->capacity)
    , refillTime(std::chrono::milliseconds::zero())
    , started(false)
{
    // warn the user about a capacity or a refill period below one
    if (this->capacity != capacity || this->refillPeriod != refillPeriod) {
        const std::string warningMessage = "RateLimiter takes the capacity "
                                           + std::to_string(this->capacity)
                                           + " and the refill period "
                                           + std::to_string(this->refillPeriod.count())
                                           + " ms in place of " + std::to_string(capacity) + " and "
                                           + std::to_string(refillPeriod.count()) + " ms";
        Utils::logWarning(warningMessage);
    }
}

RateLimiter::~RateLimiter() {}

bool RateLimiter::getAllowed(const std::chrono::milliseconds currentTime)
{
    // add the tokens of the passed time
    this->refill(currentTime);

    // bucket must hold a token
    if (this->tokenCount == 0) {
        return false;
    }

    // take a token
    --this->tokenCount;

    // action allowed successfully
    return true;
}

size_t RateLimiter::getTokenCount() const
{
    // expose the token count
    return this->tokenCount;
}

size_t RateLimiter::getCapacity() const
{
    // expose the capacity
    return this->capacity;
}

std::chrono::milliseconds RateLimiter::getRefillPeriod() const
{
    // expose the refill period
    return this->refillPeriod;
}

void RateLimiter::refill(const std::chrono::milliseconds currentTime)
{
    // start the full bucket on the first check
    if (!this->started) {
        this->started = true;
        this->refillTime = currentTime;
        return;
    }

    // restart the refill when the time went back
    if (currentTime < this->refillTime) {
        this->refillTime = currentTime;
        return;
    }

    // count the refill periods that passed
    const size_t periodCount = static_cast<size_t>((currentTime - this->refillTime)
                                                   / this->refillPeriod);
    if (periodCount == 0) {
        return;
    }

    // fill the bucket up to its capacity
    this->tokenCount = static_cast<size_t>(
        std::min(static_cast<uint64_t>(this->tokenCount) + static_cast<uint64_t>(periodCount),
                 static_cast<uint64_t>(this->capacity)));

    // keep the part of a period that passed since the last added token
    this->refillTime = this->tokenCount == this->capacity
                           ? currentTime
                           : this->refillTime
                                 + this->refillPeriod * static_cast<int64_t>(periodCount);
}

} // namespace netcom::RateLimiter
