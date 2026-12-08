#ifndef NETCOM_POLLER_H
#define NETCOM_POLLER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include <zmq.h>

#include "../include/Socket.h"

namespace netcom::Poller {

/*
 * Poll event type.
 */
enum class PollEventType : uint8_t {
    UNKNOWN = 0,               // unknown poll event
    READABLE = 1,              // socket has a message to receive
    WRITABLE = 2,              // socket takes a message to send
    READABLE_AND_WRITABLE = 3, // socket is watched for both events
};

/*
 * Poll event type to string.
 */
std::string_view fromPollEventType(PollEventType pollEventType);

/*
 * String to poll event type.
 */
PollEventType toPollEventType(std::string_view pollEventType);

/*
 * Poll status type.
 */
enum class PollStatusType : uint8_t {
    UNKNOWN = 0,     // unknown poll status
    READY = 1,       // at least one socket has an event
    TIMED_OUT = 2,   // no socket had an event within the timeout
    INTERRUPTED = 3, // a signal interrupted the poll, the caller polls again
    TERMINATED = 4,  // context of a socket is shut down
    FAILED = 5,      // poll failed for another reason
};

/*
 * Poll status type to string.
 */
std::string_view fromPollStatusType(PollStatusType pollStatusType);

/*
 * String to poll status type.
 */
PollStatusType toPollStatusType(std::string_view pollStatusType);

/*
 * Get the poll status of an error number that zmq_poll left in zmq_errno.
 */
[[nodiscard]] PollStatusType getPollStatusType(int errorNumber);

class Poller final
{
public:
    /*
     * Stable zmq_poll over sockets of the calling thread, through the C API with an explicit check.
     * The handles of the sockets are read on every poll, so a socket may be reopened between polls.
     */
    Poller();
    ~Poller();

    // delete copy constructor and copy assignment operator
    Poller(const Poller &) = delete;
    Poller &operator=(const Poller &) = delete;

    // delete move constructor and move assignment operator
    Poller(Poller &&) = delete;
    Poller &operator=(Poller &&) = delete;

public:
    /*
     * Add a socket with the events to watch and get its index for the readable and writable checks.
     */
    [[nodiscard]] size_t add(Socket::Socket &socket, PollEventType pollEventType);

    /*
     * Remove every socket.
     */
    void clear();

    /*
     * Wait up to the timeout for an event on one of the sockets.
     * A socket that is not open or belongs to another thread is left out of the poll.
     * With no socket to watch at all, the call waits for the timeout; on Linux one above 4294967 ms wraps around.
     * A negative timeout counts as zero, so a poll never waits forever.
     */
    [[nodiscard]] PollStatusType poll(std::chrono::milliseconds timeout);

public:
    /*
     * Get whether the socket of the index had a message to receive at the last poll.
     */
    [[nodiscard]] bool getReadable(size_t index) const;

    /*
     * Get whether the socket of the index took a message to send at the last poll.
     */
    [[nodiscard]] bool getWritable(size_t index) const;

    /*
     * Get the number of added sockets.
     */
    [[nodiscard]] size_t getSocketCount() const;

private:
    std::vector<Socket::Socket *> sockets;     // watched sockets in the order of their indexes
    std::vector<PollEventType> pollEventTypes; // watched events of each socket
    std::vector<zmq_pollitem_t> pollItems;     // poll items of the last poll
    std::vector<size_t> pollItemIndexes;       // poll item of each socket at the last poll
};

} // namespace netcom::Poller

#endif // NETCOM_POLLER_H
