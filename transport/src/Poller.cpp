#include "../include/Poller.h"

#include <algorithm>
#include <cerrno>
#include <limits>
#include <string>

#include "../../core/include/Utils.h"

namespace netcom::Poller {

std::string_view fromPollEventType(const PollEventType pollEventType)
{
    switch (pollEventType) {
    case PollEventType::READABLE: {
        return {"READABLE"};
    }
    case PollEventType::WRITABLE: {
        return {"WRITABLE"};
    }
    case PollEventType::READABLE_AND_WRITABLE: {
        return {"READABLE_AND_WRITABLE"};
    }
    case PollEventType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

PollEventType toPollEventType(const std::string_view pollEventType)
{
    if (pollEventType == std::string_view("READABLE")) {
        return PollEventType::READABLE;
    }
    if (pollEventType == std::string_view("WRITABLE")) {
        return PollEventType::WRITABLE;
    }
    if (pollEventType == std::string_view("READABLE_AND_WRITABLE")) {
        return PollEventType::READABLE_AND_WRITABLE;
    }
    return PollEventType::UNKNOWN;
}

std::string_view fromPollStatusType(const PollStatusType pollStatusType)
{
    switch (pollStatusType) {
    case PollStatusType::READY: {
        return {"READY"};
    }
    case PollStatusType::TIMED_OUT: {
        return {"TIMED_OUT"};
    }
    case PollStatusType::INTERRUPTED: {
        return {"INTERRUPTED"};
    }
    case PollStatusType::TERMINATED: {
        return {"TERMINATED"};
    }
    case PollStatusType::FAILED: {
        return {"FAILED"};
    }
    case PollStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

PollStatusType toPollStatusType(const std::string_view pollStatusType)
{
    if (pollStatusType == std::string_view("READY")) {
        return PollStatusType::READY;
    }
    if (pollStatusType == std::string_view("TIMED_OUT")) {
        return PollStatusType::TIMED_OUT;
    }
    if (pollStatusType == std::string_view("INTERRUPTED")) {
        return PollStatusType::INTERRUPTED;
    }
    if (pollStatusType == std::string_view("TERMINATED")) {
        return PollStatusType::TERMINATED;
    }
    if (pollStatusType == std::string_view("FAILED")) {
        return PollStatusType::FAILED;
    }
    return PollStatusType::UNKNOWN;
}

PollStatusType getPollStatusType(const int errorNumber)
{
    switch (errorNumber) {
    case EINTR: {
        return PollStatusType::INTERRUPTED;
    }
    case ETERM: {
        return PollStatusType::TERMINATED;
    }
    default: {
        return PollStatusType::FAILED;
    }
    }
}

Poller::Poller()
    : sockets()
    , pollEventTypes()
    , pollItems()
    , pollItemIndexes()
{}

Poller::~Poller() {}

size_t Poller::add(Socket::Socket &socket, const PollEventType pollEventType)
{
    // keep track of the socket and its events
    this->sockets.push_back(&socket);
    this->pollEventTypes.push_back(pollEventType);

    // expose the index of the socket
    return this->sockets.size() - 1;
}

void Poller::clear()
{
    // forget every socket and the result of the last poll
    this->sockets.clear();
    this->pollEventTypes.clear();
    this->pollItems.clear();
    this->pollItemIndexes.clear();
}

PollStatusType Poller::poll(const std::chrono::milliseconds timeout)
{
    // forget the result of the last poll
    this->pollItems.clear();
    this->pollItemIndexes.assign(this->sockets.size(), std::numeric_limits<size_t>::max());

    // watch the open sockets, the handles are read now because a socket may have been reopened
    for (size_t socketIndex = 0; socketIndex < this->sockets.size(); ++socketIndex) {
        // socket must be open, a closed one is left out of the poll
        void *socketHandle = this->sockets.at(socketIndex)->getHandle();
        if (socketHandle == nullptr) {
            continue;
        }

        // NOTE: events is a 16 bit field, so each case assigns a constant of its own
        zmq_pollitem_t pollItem = zmq_pollitem_t();
        pollItem.socket = socketHandle;
        switch (this->pollEventTypes.at(socketIndex)) {
        case PollEventType::READABLE: {
            pollItem.events = ZMQ_POLLIN;
            break;
        }
        case PollEventType::WRITABLE: {
            pollItem.events = ZMQ_POLLOUT;
            break;
        }
        case PollEventType::READABLE_AND_WRITABLE: {
            pollItem.events = ZMQ_POLLIN | ZMQ_POLLOUT;
            break;
        }
        case PollEventType::UNKNOWN:
        default: {
            pollItem.events = 0;
            break;
        }
        }

        // keep track of the poll item of the socket
        this->pollItemIndexes.at(socketIndex) = this->pollItems.size();
        this->pollItems.push_back(pollItem);
    }

    // a negative timeout never waits forever, a long one is cut to the largest int
    static constexpr int64_t maximumTimeoutCount = std::numeric_limits<int>::max();
    const int timeoutCount = static_cast<int>(std::clamp(static_cast<int64_t>(timeout.count()),
                                                         static_cast<int64_t>(0),
                                                         maximumTimeoutCount));

    // poll must not fail, libzmq takes no item pointer for an empty list and waits, on Linux 4294967 ms at most
    zmq_pollitem_t *items = this->pollItems.empty() ? nullptr : this->pollItems.data();
    const int readyCount = zmq_poll(items, static_cast<int>(this->pollItems.size()), timeoutCount);
    if (readyCount == -1) {
        // tell a signal and a shut down context from a failure
        const int errorNumber = zmq_errno();
        const PollStatusType pollStatusType = getPollStatusType(errorNumber);

        // warn the user about a failure
        if (pollStatusType == PollStatusType::FAILED) {
            const std::string warningMessage = "Poller can not poll ("
                                               + std::string(zmq_strerror(errorNumber)) + ")";
            Utils::logWarning(warningMessage);
        }

        // do not proceed further
        return pollStatusType;
    }

    // a socket must have an event
    if (readyCount == 0) {
        return PollStatusType::TIMED_OUT;
    }

    // poll ended successfully
    return PollStatusType::READY;
}

bool Poller::getReadable(const size_t index) const
{
    // index must name a socket that the last poll watched
    if (index >= this->pollItemIndexes.size()
        || this->pollItemIndexes.at(index) >= this->pollItems.size()) {
        return false;
    }

    // expose whether the socket had a message to receive
    return (this->pollItems.at(this->pollItemIndexes.at(index)).revents & ZMQ_POLLIN) != 0;
}

bool Poller::getWritable(const size_t index) const
{
    // index must name a socket that the last poll watched
    if (index >= this->pollItemIndexes.size()
        || this->pollItemIndexes.at(index) >= this->pollItems.size()) {
        return false;
    }

    // expose whether the socket took a message to send
    return (this->pollItems.at(this->pollItemIndexes.at(index)).revents & ZMQ_POLLOUT) != 0;
}

size_t Poller::getSocketCount() const
{
    // expose the number of sockets
    return this->sockets.size();
}

} // namespace netcom::Poller
