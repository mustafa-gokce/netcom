#ifndef NETCOM_RETRY_REPORT_H
#define NETCOM_RETRY_REPORT_H

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include "../include/Definitions.h"

namespace netcom::RetryReport {

/*
 * Report of a request that ended without an answer, handed to the caller after the last attempt.
 */
struct RetryReport
{
    uint64_t requestId = 0;    // request id that the latest attempt carried
    uint32_t attemptCount = 0; // attempts made, the first one and a refused send included
    std::chrono::milliseconds waitedTime
        = std::chrono::milliseconds::zero(); // time from the first attempt to the end in milliseconds
    std::chrono::milliseconds firstAttemptTime
        = std::chrono::milliseconds::zero(); // steady time of the first attempt in milliseconds
    std::chrono::milliseconds lastAttemptTime
        = std::chrono::milliseconds::zero(); // steady time of the last attempt in milliseconds
    Definitions::RequestStatusType lastRequestStatusType
        = Definitions::RequestStatusType::UNKNOWN; // status the request ended with
    std::vector<std::string> endpoints;            // endpoints of the attempts in their order
};

/*
 * Get the report as one line of text for the warning of the client.
 */
[[nodiscard]] std::string getRetryReportText(const RetryReport &retryReport);

} // namespace netcom::RetryReport

#endif // NETCOM_RETRY_REPORT_H
