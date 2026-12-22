#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/RetryReport.h"
#include "../core/include/Settings.h"
#include "../patterns/include/RequestHandler.h"
#include "../apps/ledger/include/ResponseCollector.h"
#include "../tests/TestSupport.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestResponseCollector
{
public:
    /*
     * Response collector test fixture.
     */
    TestResponseCollector()
        : responseCollector()
    {}
    ~TestResponseCollector() = default;

    /*
     * Hand a response of a request id with a body of one byte to the collector.
     */
    void addResponse(const uint64_t requestId)
    {
        // the body carries the low byte of the id so the test sees which response it holds
        static constexpr uint16_t messageType = 0x010A;
        static constexpr uint64_t byteMask = 0xFF;
        const std::vector<uint8_t> body(1, static_cast<uint8_t>(requestId & byteMask));
        this->responseCollector.onReceivedResponse(requestId, messageType, body);
    }

    /*
     * Hand the report of a request id to the collector.
     */
    void addRetryReport(const uint64_t requestId)
    {
        // the report names the request and its attempts
        static constexpr uint32_t attemptCount = 5;
        RetryReport::RetryReport retryReport;
        retryReport.requestId = requestId;
        retryReport.attemptCount = attemptCount;
        retryReport.lastRequestStatusType = Definitions::RequestStatusType::EXHAUSTED;
        retryReport.endpoints.push_back("tcp://127.0.0.1:5570");
        this->responseCollector.onReceivedRetryReport(retryReport);
    }

    // delete copy and move operators
    TestResponseCollector(const TestResponseCollector &other) = delete;
    TestResponseCollector &operator=(const TestResponseCollector &other) = delete;
    TestResponseCollector(TestResponseCollector &&other) noexcept = delete;
    TestResponseCollector &operator=(TestResponseCollector &&other) noexcept = delete;

protected:
    ResponseCollector::ResponseCollector responseCollector; // collector under test
};

TEST_CASE_METHOD(TestResponseCollector,
                 "Collector is a request handler that starts empty",
                 "[ResponseCollector][testEmpty]")
{
    // a request client takes the collector as its handler
    const RequestHandler::RequestHandler &requestHandler = responseCollector;
    REQUIRE(&requestHandler == &responseCollector);

    // nothing arrived yet
    REQUIRE(responseCollector.getKeptCount() == uint64_t{0});
    std::vector<ResponseCollector::ReceivedResponse> receivedResponses;
    std::vector<RetryReport::RetryReport> retryReports;
    responseCollector.takeResponses(receivedResponses);
    responseCollector.takeRetryReports(retryReports);
    REQUIRE(receivedResponses.empty());
    REQUIRE(retryReports.empty());
}

TEST_CASE_METHOD(TestResponseCollector,
                 "Responses are kept in their order and taken once",
                 "[ResponseCollector][testResponses]")
{
    // three responses arrive
    static constexpr uint64_t firstRequestId = 1;
    static constexpr uint64_t secondRequestId = 2;
    static constexpr uint64_t thirdRequestId = 9;
    static constexpr size_t responseCount = 3;
    addResponse(firstRequestId);
    addResponse(secondRequestId);
    addResponse(thirdRequestId);
    REQUIRE(responseCollector.getKeptCount() == responseCount);

    // the owner takes them in their order of arrival
    std::vector<ResponseCollector::ReceivedResponse> receivedResponses;
    responseCollector.takeResponses(receivedResponses);
    REQUIRE(receivedResponses.size() == responseCount);
    REQUIRE(receivedResponses.at(0).requestId == firstRequestId);
    REQUIRE(receivedResponses.at(1).requestId == secondRequestId);
    REQUIRE(receivedResponses.at(2).requestId == thirdRequestId);
    REQUIRE(receivedResponses.at(2).messageType == 0x010A);
    REQUIRE(receivedResponses.at(2).body == std::vector<uint8_t>(1, 9));

    // the collector keeps nothing, a second take is empty
    REQUIRE(responseCollector.getKeptCount() == uint64_t{0});
    responseCollector.takeResponses(receivedResponses);
    REQUIRE(receivedResponses.empty());
}

TEST_CASE_METHOD(TestResponseCollector,
                 "Retry reports are kept in their order and taken once",
                 "[ResponseCollector][testRetryReports]")
{
    // two reports arrive
    static constexpr uint64_t firstRequestId = 4;
    static constexpr uint64_t secondRequestId = 5;
    static constexpr size_t reportCount = 2;
    static constexpr uint32_t attemptCount = 5;
    static constexpr size_t endpointCount = 1;
    addRetryReport(firstRequestId);
    addRetryReport(secondRequestId);
    REQUIRE(responseCollector.getKeptCount() == reportCount);

    // the owner takes them in their order of arrival
    std::vector<RetryReport::RetryReport> retryReports;
    responseCollector.takeRetryReports(retryReports);
    REQUIRE(retryReports.size() == reportCount);
    REQUIRE(retryReports.at(0).requestId == firstRequestId);
    REQUIRE(retryReports.at(1).requestId == secondRequestId);
    REQUIRE(retryReports.at(1).attemptCount == attemptCount);
    REQUIRE(retryReports.at(1).lastRequestStatusType == Definitions::RequestStatusType::EXHAUSTED);
    REQUIRE(retryReports.at(1).endpoints.size() == endpointCount);

    // the collector keeps nothing, a second take is empty
    REQUIRE(responseCollector.getKeptCount() == uint64_t{0});
    responseCollector.takeRetryReports(retryReports);
    REQUIRE(retryReports.empty());
}

TEST_CASE_METHOD(TestResponseCollector,
                 "Responses and reports are kept apart",
                 "[ResponseCollector][testApart]")
{
    // taking one kind leaves the other
    static constexpr uint64_t requestId = 3;
    static constexpr size_t singleCount = 1;
    addResponse(requestId);
    addRetryReport(requestId);
    std::vector<ResponseCollector::ReceivedResponse> receivedResponses;
    responseCollector.takeResponses(receivedResponses);
    REQUIRE(receivedResponses.size() == singleCount);
    REQUIRE(responseCollector.getKeptCount() == uint64_t{1});
    std::vector<RetryReport::RetryReport> retryReports;
    responseCollector.takeRetryReports(retryReports);
    REQUIRE(retryReports.size() == singleCount);
    REQUIRE(responseCollector.getKeptCount() == uint64_t{0});
}

TEST_CASE_METHOD(TestResponseCollector,
                 "Taking replaces what the caller held",
                 "[ResponseCollector][testTakeReplaces]")
{
    // the output vectors hold old content that a take must not keep
    static constexpr uint64_t oldRequestId = 77;
    static constexpr uint64_t newRequestId = 1;
    static constexpr size_t singleCount = 1;
    std::vector<ResponseCollector::ReceivedResponse> receivedResponses(1);
    receivedResponses.front().requestId = oldRequestId;
    std::vector<RetryReport::RetryReport> retryReports(1);
    retryReports.front().requestId = oldRequestId;

    // a take without news empties them
    responseCollector.takeResponses(receivedResponses);
    responseCollector.takeRetryReports(retryReports);
    REQUIRE(receivedResponses.empty());
    REQUIRE(retryReports.empty());

    // a take with news holds the news only
    addResponse(newRequestId);
    receivedResponses.resize(2);
    responseCollector.takeResponses(receivedResponses);
    REQUIRE(receivedResponses.size() == singleCount);
    REQUIRE(receivedResponses.front().requestId == newRequestId);
}

TEST_CASE_METHOD(TestResponseCollector,
                 "A collector that is never emptied keeps the newest responses only",
                 "[ResponseCollector][testResponseBound]")
{
    // twice the bound arrives
    const size_t responseCount = Settings::MaximumPendingRequests * 2;
    for (size_t requestId = 1; requestId <= responseCount; ++requestId) {
        addResponse(requestId);
    }

    // the bound holds and the oldest ones went first
    REQUIRE(responseCollector.getKeptCount() == Settings::MaximumPendingRequests);
    std::vector<ResponseCollector::ReceivedResponse> receivedResponses;
    responseCollector.takeResponses(receivedResponses);
    REQUIRE(receivedResponses.size() == Settings::MaximumPendingRequests);
    REQUIRE(receivedResponses.front().requestId == Settings::MaximumPendingRequests + 1);
    REQUIRE(receivedResponses.back().requestId == responseCount);
}

TEST_CASE_METHOD(TestResponseCollector,
                 "A collector that is never emptied keeps the newest reports only",
                 "[ResponseCollector][testReportBound]")
{
    // twice the bound arrives
    const size_t reportCount = Settings::MaximumPendingRequests * 2;
    for (size_t requestId = 1; requestId <= reportCount; ++requestId) {
        addRetryReport(requestId);
    }

    // the bound holds and the oldest ones went first
    REQUIRE(responseCollector.getKeptCount() == Settings::MaximumPendingRequests);
    std::vector<RetryReport::RetryReport> retryReports;
    responseCollector.takeRetryReports(retryReports);
    REQUIRE(retryReports.size() == Settings::MaximumPendingRequests);
    REQUIRE(retryReports.front().requestId == Settings::MaximumPendingRequests + 1);
    REQUIRE(retryReports.back().requestId == reportCount);
}

TEST_CASE_METHOD(TestResponseCollector,
                 "Exactly the bound of both kinds fits",
                 "[ResponseCollector][testExactBound]")
{
    // the bound itself is not exceeded, nothing is dropped
    for (size_t requestId = 1; requestId <= Settings::MaximumPendingRequests; ++requestId) {
        addResponse(requestId);
        addRetryReport(requestId);
    }
    REQUIRE(responseCollector.getKeptCount() == Settings::MaximumPendingRequests * 2);
    std::vector<ResponseCollector::ReceivedResponse> receivedResponses;
    responseCollector.takeResponses(receivedResponses);
    REQUIRE(receivedResponses.front().requestId == uint64_t{1});
}

TEST_CASE_METHOD(TestResponseCollector,
                 "Two threads hand over responses without a loss or a repeat",
                 "[ResponseCollector][testThreads]")
{
    // a thread of the request client adds responses, the owner takes them at the same time
    static constexpr uint64_t responseCount = 5000;
    std::atomic<uint64_t> addedCount(0);
    std::thread clientThread([this, &addedCount]() {
        for (uint64_t requestId = 1; requestId <= responseCount; ++requestId) {
            addResponse(requestId);
            addRetryReport(requestId);
            addedCount.store(requestId);
        }
    });

    // the owner collects until the last response arrived, the bound may drop old ones
    std::vector<uint64_t> takenIds;
    uint64_t lastTakenId = 0;
    const bool lastTaken = TestSupport::waitFor([this, &takenIds, &lastTakenId]() {
        std::vector<ResponseCollector::ReceivedResponse> receivedResponses;
        std::vector<RetryReport::RetryReport> retryReports;
        responseCollector.takeResponses(receivedResponses);
        responseCollector.takeRetryReports(retryReports);
        std::for_each(receivedResponses.cbegin(),
                      receivedResponses.cend(),
                      [&takenIds,
                       &lastTakenId](const ResponseCollector::ReceivedResponse &response) {
                          takenIds.push_back(response.requestId);
                          lastTakenId = response.requestId;
                      });
        return lastTakenId == responseCount;
    });
    clientThread.join();
    REQUIRE(lastTaken);
    REQUIRE(addedCount.load() == responseCount);

    // every id arrived at most once and in increasing order
    REQUIRE(std::is_sorted(takenIds.cbegin(), takenIds.cend()));
    REQUIRE(std::adjacent_find(takenIds.cbegin(), takenIds.cend()) == takenIds.cend());
}
