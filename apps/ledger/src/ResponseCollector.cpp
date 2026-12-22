#include "../include/ResponseCollector.h"

#include <string>

#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"

namespace netcom::ResponseCollector {

ResponseCollector::ResponseCollector()
    : collectorMutex()
    , receivedResponses()
    , retryReports()
{}

ResponseCollector::~ResponseCollector() {}

void ResponseCollector::onReceivedResponse(const uint64_t requestId,
                                           const uint16_t messageType,
                                           const std::vector<uint8_t> &body)
{
    // keep the response in its order of arrival
    ReceivedResponse receivedResponse;
    receivedResponse.requestId = requestId;
    receivedResponse.messageType = messageType;
    receivedResponse.body = body;
    bool droppedOldest = false;
    {
        const std::lock_guard<std::mutex> locker(this->collectorMutex);
        this->receivedResponses.push_back(receivedResponse);

        // the owner that never takes its responses must not grow the list without a bound
        droppedOldest = this->receivedResponses.size() > Settings::MaximumPendingRequests;
        if (droppedOldest) {
            this->receivedResponses.erase(this->receivedResponses.begin());
        }
    }

    // warn the user
    if (droppedOldest) {
        const std::string warningMessage = "Response collector dropped its oldest response, "
                                           + std::to_string(Settings::MaximumPendingRequests)
                                           + " wait to be taken";
        Utils::logWarning(warningMessage);
    }
}

void ResponseCollector::onReceivedRetryReport(const RetryReport::RetryReport &retryReport)
{
    // keep the report in its order of arrival
    bool droppedOldest = false;
    {
        const std::lock_guard<std::mutex> locker(this->collectorMutex);
        this->retryReports.push_back(retryReport);

        // the owner that never takes its reports must not grow the list without a bound
        droppedOldest = this->retryReports.size() > Settings::MaximumPendingRequests;
        if (droppedOldest) {
            this->retryReports.erase(this->retryReports.begin());
        }
    }

    // warn the user
    if (droppedOldest) {
        const std::string warningMessage = "Response collector dropped its oldest retry report, "
                                           + std::to_string(Settings::MaximumPendingRequests)
                                           + " wait to be taken";
        Utils::logWarning(warningMessage);
    }
}

void ResponseCollector::takeResponses(std::vector<ReceivedResponse> &takenResponses)
{
    // hand over what arrived and keep nothing
    takenResponses.clear();
    const std::lock_guard<std::mutex> locker(this->collectorMutex);
    takenResponses.swap(this->receivedResponses);
}

void ResponseCollector::takeRetryReports(std::vector<RetryReport::RetryReport> &takenReports)
{
    // hand over what arrived and keep nothing
    takenReports.clear();
    const std::lock_guard<std::mutex> locker(this->collectorMutex);
    takenReports.swap(this->retryReports);
}

size_t ResponseCollector::getKeptCount() const
{
    // expose the number of responses and reports that wait to be taken
    const std::lock_guard<std::mutex> locker(this->collectorMutex);
    return this->receivedResponses.size() + this->retryReports.size();
}

} // namespace netcom::ResponseCollector
