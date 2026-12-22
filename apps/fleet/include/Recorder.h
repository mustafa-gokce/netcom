#ifndef NETCOM_RECORDER_H
#define NETCOM_RECORDER_H

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Poller.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/RecordWriter.h"

namespace netcom::Recorder {

class Recorder final : public GenericWorker::GenericWorker
{
public:
    /*
     * The receiving thread of the recorder in the Black Box shape.
     * A PULL connects to the durable output of every proxy node it records.
     * An inproc PUSH feeds the writer thread that the recorder owns.
     * The PULL takes a batch only when the inproc PUSH can take it, so a full writer queue stops the receiving.
     * Then the durable path blocks up to the devices instead of dropping.
     * A message that is not a device frame and a batch envelope is counted and dropped.
     * At the stop the batches that wait in the PULL still go to the writer, for at most the request timeout.
     * A batch that the writer did not take then is counted as failed, never lost in silence.
     */
    explicit Recorder(Context::Context &context,
                      const Clock::Clock &clock,
                      std::string_view name,
                      const std::vector<std::string> &sourceEndpoints,
                      const std::string &directory,
                      uint64_t rotateSize,
                      const SocketOptions::SocketOptions &sourceSocketOptions);
    ~Recorder() final;

    // delete copy constructor and copy assignment operator
    Recorder(const Recorder &) = delete;
    Recorder &operator=(const Recorder &) = delete;

    // delete move constructor and move assignment operator
    Recorder(Recorder &&) = delete;
    Recorder &operator=(Recorder &&) = delete;

public:
    /*
     * Stop the loop of the recorder through its flag and join the thread, then the writer stops.
     */
    void stop() final;

public:
    /*
     * Get the number of batches received from the proxy.
     */
    [[nodiscard]] uint64_t getReceivedCount() const;

    /*
     * Get the number of messages dropped because they are not batches.
     */
    [[nodiscard]] uint64_t getMalformedCount() const;

    /*
     * Get the number of records that the writer wrote.
     */
    [[nodiscard]] uint64_t getRecordCount() const;

    /*
     * Get the number of records that the writer could not write.
     */
    [[nodiscard]] uint64_t getFailedCount() const;

    /*
     * Get the number of journal files of this run.
     */
    [[nodiscard]] uint64_t getFileCount() const;

protected:
    /*
     * Start the writer, then open the inproc PUSH and the PULL in the thread of the recorder.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Hand the batches that wait to the writer, close the sockets, then stop the writer so that it writes them.
     */
    void closeSockets() final;

    /*
     * Poll the PULL only while the writer has room and hand its batches over, until the stop flag is set.
     */
    void runLoop(Reactor::Reactor &reactor) final;

    /*
     * The loop reads its sockets itself, the reactor hands it nothing.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * The recorder has no timers, its writer keeps the flush period.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Receive batches of the PULL while the writer has room for them, at most one queue.
     * Get false when the PULL had no more batch, true when the writer is full or the queue was taken.
     */
    [[nodiscard]] bool receiveBatches(Poller::Poller &writerPoller);

    /*
     * Check that a message is a device frame and a batch envelope and make it the record that waits.
     * Get false and count the message when it is not a batch.
     */
    [[nodiscard]] bool takeBatch(const std::vector<zmq::message_t> &frames);

    /*
     * Hand the record that waits to the writer without waiting, get whether the writer took it.
     */
    [[nodiscard]] bool sendPendingRecord();

    /*
     * Hand the record that waits and the batches of the PULL to the writer at the stop, up to the request timeout.
     */
    void drainBatches();

private:
    const std::vector<std::string> sourceEndpoints;         // durable outputs of the proxy nodes
    const SocketOptions::SocketOptions sourceSocketOptions; // options of the PULL
    const std::string writerEndpoint;                       // inproc endpoint of the writer
    RecordWriter::RecordWriter recordWriter;                // writer thread
    Socket::Socket sourceSocket;                            // PULL of the proxy
    Socket::Socket writerSocket;                            // inproc PUSH to the writer
    std::vector<zmq::message_t> pendingFrames;              // record that waits for the writer
    bool pending;                                           // a record waits
    std::atomic<bool> stopRequested;                        // stop flag of the loop
    std::atomic<uint64_t> receivedCount;                    // batches received
    std::atomic<uint64_t> malformedCount;                   // messages dropped
    std::atomic<uint64_t> refusedCount;                     // records that the writer did not take
};

} // namespace netcom::Recorder

#endif // NETCOM_RECORDER_H
