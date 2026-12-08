#include "../include/RetryReport.h"

#include <numeric>

namespace netcom::RetryReport {

std::string getRetryReportText(const RetryReport &retryReport)
{
    // join the endpoints of the attempts
    const std::string endpointsAsText = std::accumulate(retryReport.endpoints.cbegin(),
                                                        retryReport.endpoints.cend(),
                                                        std::string(),
                                                        [](const std::string &text,
                                                           const std::string &endpoint) {
                                                            return text.empty()
                                                                       ? endpoint
                                                                       : text + ", " + endpoint;
                                                        });

    // get the attempt count with its unit in the singular for one attempt
    const std::string attemptsAsText = std::to_string(retryReport.attemptCount)
                                       + (retryReport.attemptCount == 1 ? " attempt" : " attempts");

    // expose the status, the attempts, the waited time and the endpoints of the request
    return "request " + std::to_string(retryReport.requestId) + " "
           + std::string(Definitions::fromRequestStatusType(retryReport.lastRequestStatusType))
           + " after " + attemptsAsText + " in " + std::to_string(retryReport.waitedTime.count())
           + " ms, endpoints: " + (endpointsAsText.empty() ? "none" : endpointsAsText);
}

} // namespace netcom::RetryReport
