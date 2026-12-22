#ifndef NETCOM_JOB_CLIENT_HANDLER_H
#define NETCOM_JOB_CLIENT_HANDLER_H

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "../include/JobqDefinitions.h"
#include "../include/JobqMessages.h"

namespace netcom::JobClientHandler {

class JobClientHandler
{
public:
    /*
     * Listener of a job client, called in the thread that owns the client.
     * Every submitted job ends with exactly one call of onReceivedResult or onFailedJob.
     */
    JobClientHandler() = default;
    virtual ~JobClientHandler();

    // delete copy constructor and copy assignment operator
    JobClientHandler(const JobClientHandler &) = delete;
    JobClientHandler &operator=(const JobClientHandler &) = delete;

    // delete move constructor and move assignment operator
    JobClientHandler(JobClientHandler &&) = delete;
    JobClientHandler &operator=(JobClientHandler &&) = delete;

public:
    /*
     * Listen for the acceptance of a job by the broker, with the jobs queued for its service.
     */
    virtual void onAcceptedJob(uint64_t jobId, uint64_t queuedCount) = 0;

    /*
     * Listen for one chunk of a large result, the data is valid only during the call.
     * A chunk of a new attempt restarts the result from chunk zero.
     */
    virtual void onReceivedChunk(
        uint64_t jobId, uint32_t attempt, uint64_t chunkIndex, const uint8_t *data, size_t size)
        = 0;

    /*
     * Listen for the result of a job, an inline result or the end of a checked large result.
     */
    virtual void onReceivedResult(uint64_t jobId, const JobqMessages::ResultMessage &resultMessage)
        = 0;

    /*
     * Listen for the end of a job without a result: rejected, failed, dead-lettered or given up, with the reason.
     */
    virtual void onFailedJob(uint64_t jobId,
                             JobqDefinitions::JobqStatusType jobqStatusType,
                             std::string_view reasonText)
        = 0;
};

} // namespace netcom::JobClientHandler

#endif // NETCOM_JOB_CLIENT_HANDLER_H
