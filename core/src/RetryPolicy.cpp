#include "../include/RetryPolicy.h"

#include <algorithm>
#include <limits>
#include <string>

#include "../include/Settings.h"
#include "../include/Utils.h"

namespace netcom::RetryPolicy {

namespace {

/*
 * Get a delay limited to the delays that the jitter can draw, from zero to the largest 32 bit count.
 */
[[nodiscard]] std::chrono::milliseconds getDrawableDelay(const std::chrono::milliseconds delay)
{
    // expose the delay within the drawable delays
    static constexpr std::chrono::milliseconds largestDelay = std::chrono::milliseconds(
        std::numeric_limits<uint32_t>::max());
    return std::clamp(delay, std::chrono::milliseconds::zero(), largestDelay);
}

} // namespace

RetryPolicy::RetryPolicy(const uint32_t seed)
    : RetryPolicy(seed,
                  Settings::RETRY_BASE_DELAY_MSEC,
                  Settings::RETRY_MAXIMUM_DELAY_MSEC,
                  Settings::MAXIMUM_RETRY_COUNT)
{}

RetryPolicy::RetryPolicy(const uint32_t seed,
                         const std::chrono::milliseconds baseDelay,
                         const std::chrono::milliseconds maximumDelay,
                         const uint32_t maximumRetryCount)
    : baseDelay(getDrawableDelay(baseDelay))
    , maximumDelay(std::max(getDrawableDelay(baseDelay), getDrawableDelay(maximumDelay)))
    , maximumRetryCount(maximumRetryCount)
    , generator(seed)
{
    // warn the user about a delay outside the drawable delays
    if (this->baseDelay != baseDelay || this->maximumDelay != maximumDelay) {
        const std::string warningMessage = "RetryPolicy takes the base delay "
                                           + std::to_string(this->baseDelay.count())
                                           + " ms and the maximum delay "
                                           + std::to_string(this->maximumDelay.count())
                                           + " ms in place of " + std::to_string(baseDelay.count())
                                           + " ms and " + std::to_string(maximumDelay.count())
                                           + " ms";
        Utils::logWarning(warningMessage);
    }
}

RetryPolicy::~RetryPolicy() {}

std::chrono::milliseconds RetryPolicy::getDelay(const uint32_t attempt)
{
    // draw a 32 bit value of the generator
    static constexpr uint32_t drawBitCount = 32;
    const uint64_t draw = static_cast<uint64_t>(this->generator());

    // expose the draw scaled from the 32 bit range to the range from zero to the maximum delay
    const uint64_t maximumDelayCount = static_cast<uint64_t>(this->getMaximumDelay(attempt).count());
    const uint64_t delayCount = (draw * (maximumDelayCount + 1)) >> drawBitCount;
    return std::chrono::milliseconds(static_cast<int64_t>(delayCount));
}

std::chrono::milliseconds RetryPolicy::getMaximumDelay(const uint32_t attempt) const
{
    // double the base delay per attempt until the maximum delay is reached
    std::chrono::milliseconds delay = this->baseDelay;
    for (uint32_t step = 0; step < attempt && delay < this->maximumDelay; ++step) {
        delay = std::min(2 * delay, this->maximumDelay);
    }

    // expose the delay
    return delay;
}

bool RetryPolicy::getExhausted(const uint32_t attempt) const
{
    // expose whether every retry is used
    return attempt >= this->maximumRetryCount;
}

std::chrono::milliseconds RetryPolicy::getBaseDelay() const
{
    // expose the base delay
    return this->baseDelay;
}

std::chrono::milliseconds RetryPolicy::getMaximumDelay() const
{
    // expose the maximum delay
    return this->maximumDelay;
}

uint32_t RetryPolicy::getMaximumRetryCount() const
{
    // expose the maximum retry count
    return this->maximumRetryCount;
}

} // namespace netcom::RetryPolicy
