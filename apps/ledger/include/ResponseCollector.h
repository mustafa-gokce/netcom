#ifndef NETCOM_RESPONSE_COLLECTOR_H
#define NETCOM_RESPONSE_COLLECTOR_H

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

#include "../../../core/include/RetryReport.h"
#include "../../../patterns/include/RequestHandler.h"

namespace netcom::ResponseCollector {

/*
 * Response that a request client received.
 */
struct ReceivedResponse
{
    uint64_t requestId = 0;    // request id of the answered request
    uint16_t messageType = 0;  // message type of the response
    std::vector<uint8_t> body; // MessagePack body of the response
};

class ResponseCollector final : public RequestHandler::RequestHandler
{
public:
    /*
     * Handler of one RequestClient that keeps what arrives until its owner takes it.
     * An owner with several request clients, one per shard, gives each its own collector, so request ids never mix.
     * The request client calls it in its own thread and the owner takes what arrived from any thread, a lock guards both.
     * It keeps at most the maximum pending requests of Settings of each kind, the oldest one goes first.
     */
    ResponseCollector();
    ~ResponseCollector() final;

    // delete copy constructor and copy assignment operator
    ResponseCollector(const ResponseCollector &) = delete;
    ResponseCollector &operator=(const ResponseCollector &) = delete;

    // delete move constructor and move assignment operator
    ResponseCollector(ResponseCollector &&) = delete;
    ResponseCollector &operator=(ResponseCollector &&) = delete;

public:
    /*
     * Listen for a response of the request client.
     */
    void onReceivedResponse(uint64_t requestId,
                            uint16_t messageType,
                            const std::vector<uint8_t> &body) final;

    /*
     * Listen for the report of a request that ended without a response.
     */
    void onReceivedRetryReport(const RetryReport::RetryReport &retryReport) final;

    /*
     * Move the kept responses to the caller in their order of arrival.
     */
    void takeResponses(std::vector<ReceivedResponse> &takenResponses);

    /*
     * Move the kept retry reports to the caller in their order of arrival.
     */
    void takeRetryReports(std::vector<RetryReport::RetryReport> &takenReports);

public:
    /*
     * Get the number of kept responses and retry reports.
     */
    [[nodiscard]] size_t getKeptCount() const;

private:
    mutable std::mutex collectorMutex;               // lock of the kept responses and retry reports
    std::vector<ReceivedResponse> receivedResponses; // responses in their order of arrival
    std::vector<RetryReport::RetryReport> retryReports; // retry reports in their order of arrival
};

} // namespace netcom::ResponseCollector

#endif // NETCOM_RESPONSE_COLLECTOR_H
