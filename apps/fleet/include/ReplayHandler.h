#ifndef NETCOM_REPLAY_HANDLER_H
#define NETCOM_REPLAY_HANDLER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "../../../core/include/Clock.h"
#include "../../../message/include/MessageJournal.h"
#include "../../../transport/include/Socket.h"
#include "../include/FleetMessages.h"

namespace netcom::ReplayHandler {

class ReplayHandler
{
public:
    /*
     * Listener of a replay, called in the thread that runs the replayer.
     */
    ReplayHandler() = default;
    virtual ~ReplayHandler();

    // delete copy constructor and copy assignment operator
    ReplayHandler(const ReplayHandler &) = delete;
    ReplayHandler &operator=(const ReplayHandler &) = delete;

    // delete move constructor and move assignment operator
    ReplayHandler(ReplayHandler &&) = delete;
    ReplayHandler &operator=(ReplayHandler &&) = delete;

public:
    /*
     * Listen for a record of the recording at its time.
     */
    virtual void onReplayedRecord(const MessageJournal::JournalRecord &journalRecord) = 0;

    /*
     * Listen for corrupt bytes that the replay skipped, with the offset in the file where they start.
     */
    virtual void onSkippedBytes(const std::string &fileName, uint64_t offset, uint64_t byteCount) = 0;
};

class ReplaySummary final : public ReplayHandler
{
public:
    /*
     * Handler of a replay that decodes the batches of the records and counts what a recording holds.
     * The batch sequence of every device must grow by one, a larger step is a gap of missing batches.
     * A batch whose sequence does not grow is a repeated batch, as after the restart of a device.
     * With publishing on, the samples of every batch go out as live samples on the socket, topic frame and envelope.
     * A sample has the sequence of its topic, which counts from 1 in this replay, and the time of the replay.
     * The socket must be open and belong to the thread that replays.
     */
    explicit ReplaySummary(Socket::Socket &publishSocket, const Clock::Clock &clock);
    ~ReplaySummary() final;

    // delete copy constructor and copy assignment operator
    ReplaySummary(const ReplaySummary &) = delete;
    ReplaySummary &operator=(const ReplaySummary &) = delete;

    // delete move constructor and move assignment operator
    ReplaySummary(ReplaySummary &&) = delete;
    ReplaySummary &operator=(ReplaySummary &&) = delete;

public:
    /*
     * Count the batch of a record and publish its samples when publishing is on.
     */
    void onReplayedRecord(const MessageJournal::JournalRecord &journalRecord) final;

    /*
     * Report the corrupt bytes that the replay skipped on the standard output.
     */
    void onSkippedBytes(const std::string &fileName, uint64_t offset, uint64_t byteCount) final;

    /*
     * Set whether the samples of the batches are published on the socket.
     */
    void setPublishing(bool publishing);

public:
    /*
     * Get the number of batches that were decoded.
     */
    [[nodiscard]] uint64_t getBatchCount() const;

    /*
     * Get the number of samples of the decoded batches.
     */
    [[nodiscard]] uint64_t getSampleCount() const;

    /*
     * Get the number of records that are no batch or do not decode.
     */
    [[nodiscard]] uint64_t getUndecodedCount() const;

    /*
     * Get the number of batches that are missing between the batches of a device.
     */
    [[nodiscard]] uint64_t getGapCount() const;

    /*
     * Get the number of batches whose sequence did not grow.
     */
    [[nodiscard]] uint64_t getRepeatedCount() const;

    /*
     * Get the number of samples that were published.
     */
    [[nodiscard]] uint64_t getPublishedCount() const;

    /*
     * Get the number of samples that the socket refused.
     */
    [[nodiscard]] uint64_t getRefusedCount() const;

    /*
     * Get the number of devices that the batches name.
     */
    [[nodiscard]] size_t getDeviceCount() const;

private:
    /*
     * Count a batch of a device with its sequence and its samples, and publish the samples.
     */
    void onBatch(const std::string &deviceName,
                 uint64_t batchSequence,
                 const std::vector<FleetMessages::SampleValue> &sampleValues);

private:
    Socket::Socket &publishSocket;                  // reference for the publish socket
    const Clock::Clock &clock;                      // reference for clock
    bool publishing;                                // samples go out on the socket
    std::map<std::string, uint64_t> batchSequences; // sequence of the last batch of every device
    std::map<std::string, uint64_t>
        topicSequences;      // sequence of the last published sample of every topic
    uint64_t batchCount;     // batches decoded
    uint64_t sampleCount;    // samples of the batches
    uint64_t undecodedCount; // records that are no batch
    uint64_t gapCount;       // batches missing between batches
    uint64_t repeatedCount;  // batches whose sequence did not grow
    uint64_t publishedCount; // samples published
    uint64_t refusedCount;   // samples that the socket refused
};

} // namespace netcom::ReplayHandler

#endif // NETCOM_REPLAY_HANDLER_H
