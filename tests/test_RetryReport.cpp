#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/RetryReport.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestRetryReport
{
public:
    /*
     * Retry report test fixture.
     */
    TestRetryReport() = default;
    ~TestRetryReport() = default;

    // delete copy and move operators
    TestRetryReport(const TestRetryReport &other) = delete;
    TestRetryReport &operator=(const TestRetryReport &other) = delete;
    TestRetryReport(TestRetryReport &&other) noexcept = delete;
    TestRetryReport &operator=(TestRetryReport &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestRetryReport, "New report is empty", "[RetryReport][testDefaults]")
{
    // check every field of a new report
    const RetryReport::RetryReport retryReport;
    REQUIRE(retryReport.requestId == static_cast<uint64_t>(0));
    REQUIRE(retryReport.attemptCount == static_cast<uint32_t>(0));
    REQUIRE(retryReport.waitedTime == 0ms);
    REQUIRE(retryReport.firstAttemptTime == 0ms);
    REQUIRE(retryReport.lastAttemptTime == 0ms);
    REQUIRE(retryReport.lastRequestStatusType == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(retryReport.endpoints.empty());
}

TEST_CASE_METHOD(TestRetryReport,
                 "Report text names the status, the attempts and the endpoints",
                 "[RetryReport][getRetryReportText]")
{
    // fill a report of an exhausted request over two endpoints
    RetryReport::RetryReport retryReport;
    retryReport.requestId = 42;
    retryReport.attemptCount = 5;
    retryReport.waitedTime = 12750ms;
    retryReport.firstAttemptTime = 1000ms;
    retryReport.lastAttemptTime = 13750ms;
    retryReport.lastRequestStatusType = Definitions::RequestStatusType::EXHAUSTED;
    retryReport.endpoints = {"tcp://127.0.0.1:5555", "tcp://127.0.0.1:5556"};

    // check the text
    REQUIRE(RetryReport::getRetryReportText(retryReport)
            == "request 42 EXHAUSTED after 5 attempts in 12750 ms, endpoints: "
               "tcp://127.0.0.1:5555, tcp://127.0.0.1:5556");
}

TEST_CASE_METHOD(TestRetryReport,
                 "Report text of one attempt uses the singular",
                 "[RetryReport][testSingleAttempt]")
{
    // fill a report of a request that timed out once
    RetryReport::RetryReport retryReport;
    retryReport.requestId = 1;
    retryReport.attemptCount = 1;
    retryReport.waitedTime = 2500ms;
    retryReport.lastRequestStatusType = Definitions::RequestStatusType::TIMED_OUT;
    retryReport.endpoints = {"inproc://ledger"};

    // check the text
    REQUIRE(RetryReport::getRetryReportText(retryReport)
            == "request 1 TIMED_OUT after 1 attempt in 2500 ms, endpoints: inproc://ledger");
}

TEST_CASE_METHOD(TestRetryReport,
                 "Report text without endpoints says none",
                 "[RetryReport][testNoEndpoints]")
{
    // check the text of a cancelled request that never left the client
    RetryReport::RetryReport retryReport;
    retryReport.requestId = 7;
    retryReport.lastRequestStatusType = Definitions::RequestStatusType::CANCELLED;
    REQUIRE(RetryReport::getRetryReportText(retryReport)
            == "request 7 CANCELLED after 0 attempts in 0 ms, endpoints: none");
}
