#include "../include/ThreadPipe.h"

#include <chrono>
#include <string>
#include <vector>

#include "../../core/include/Utils.h"

namespace netcom::ThreadPipe {

ThreadPipe::ThreadPipe(Context::Context &context, const std::string_view endpoint, const bool bound)
    : context(context)
    , endpoint(endpoint)
    , bound(bound)
    , socket(context, Definitions::SocketType::PAIR, bound ? "bound pipe" : "connected pipe")
{}

ThreadPipe::~ThreadPipe() {}

Definitions::SocketStatusType ThreadPipe::open()
{
    // a command that is not read when the pipe closes is of no use, so the pipe does not linger
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = std::chrono::milliseconds::zero();

    // socket must open
    const Definitions::SocketStatusType openStatusType = this->socket.open(socketOptions);
    if (openStatusType != Definitions::SocketStatusType::OPENED) {
        return openStatusType;
    }

    // end must be bound or connected, a bound endpoint that another pipe holds fails here
    const Definitions::SocketStatusType endStatusType = this->bound
                                                            ? this->socket.bind(this->endpoint)
                                                            : this->socket.connect(this->endpoint);
    if (endStatusType != Definitions::SocketStatusType::BOUND
        && endStatusType != Definitions::SocketStatusType::CONNECTED) {
        this->socket.close();
        return endStatusType;
    }

    // end opened successfully
    return endStatusType;
}

Definitions::SocketStatusType ThreadPipe::sendCommand(
    const Definitions::ThreadCommandType threadCommandType)
{
    // command must be known
    if (threadCommandType == Definitions::ThreadCommandType::UNKNOWN) {
        // warn the user
        const std::string warningMessage = "Thread pipe " + this->endpoint
                                           + " can not send an unknown command";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::SEND_FAILED;
    }

    // build the frame of one byte
    const uint8_t commandByte = Definitions::fromThreadCommandType(threadCommandType);
    std::vector<zmq::message_t> frames;
    frames.emplace_back(&commandByte, sizeof(commandByte));

    // send without waiting, a pipe without a peer or with a full queue must not block its thread
    return this->socket.send(frames, true);
}

Definitions::SocketStatusType ThreadPipe::receiveCommand(
    Definitions::ThreadCommandType &threadCommandType, const bool nonBlocking)
{
    // start with no command
    threadCommandType = Definitions::ThreadCommandType::UNKNOWN;

    // message must be received
    std::vector<zmq::message_t> frames;
    const Definitions::SocketStatusType receiveStatusType = this->socket.receive(frames,
                                                                                 nonBlocking);
    if (receiveStatusType != Definitions::SocketStatusType::RECEIVED) {
        return receiveStatusType;
    }

    // message must be one frame of one byte, anything else stays an unknown command
    if (frames.size() != 1 || frames.at(0).size() != sizeof(uint8_t)) {
        // warn the user
        const std::string warningMessage = "Thread pipe " + this->endpoint
                                           + " received a malformed command";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return receiveStatusType;
    }

    // convert the byte
    threadCommandType = Definitions::toThreadCommandType(*frames.at(0).data<uint8_t>());

    // command received successfully
    return receiveStatusType;
}

void ThreadPipe::close()
{
    // unbind an open bound end, libzmq frees the endpoint only a moment after the close otherwise
    if (this->bound && this->socket.getOpened() && !this->context.getShutDown()) {
        [[maybe_unused]] const Definitions::SocketStatusType unbindStatusType = this->socket.unbind(
            this->endpoint);
    }

    // close the socket
    this->socket.close();
}

Socket::Socket &ThreadPipe::getSocket()
{
    // expose the socket
    return this->socket;
}

std::string ThreadPipe::getEndpoint() const
{
    // expose the endpoint
    return this->endpoint;
}

bool ThreadPipe::getBound() const
{
    // expose whether the end binds
    return this->bound;
}

} // namespace netcom::ThreadPipe
