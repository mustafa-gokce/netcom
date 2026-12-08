#include "../include/ControlClient.h"

#include <vector>

#include <zmq.hpp>

#include "../../core/include/Utils.h"
#include "../../message/include/Envelope.h"
#include "../../transport/include/Poller.h"
#include "../../transport/include/SocketOptions.h"

namespace netcom::ControlClient {

namespace {

/*
 * Get whether a poll timed out before the deadline although the clock moved during it.
 * NOTE: the poll counts on the coarser clock of libzmq and may end a little before the deadline.
 */
[[nodiscard]] bool getPollEndedEarly(const Poller::PollStatusType pollStatusType,
                                     const std::chrono::milliseconds pollStartTime,
                                     const std::chrono::milliseconds pollEndTime,
                                     const std::chrono::milliseconds deadline)
{
    // expose whether the poll timed out early on a clock that moves
    return pollStatusType == Poller::PollStatusType::TIMED_OUT && pollEndTime < deadline
           && pollEndTime > pollStartTime;
}

} // namespace

ControlClient::ControlClient(Context::Context &context,
                             const Clock::Clock &clock,
                             const std::string_view name)
    : clock(clock)
    , socket(context, Definitions::SocketType::DEALER, name)
    , endpoint()
    , nextRequestId(1)
{}

ControlClient::~ControlClient()
{
    // invoke clean up procedure
    this->close();
}

Definitions::SocketStatusType ControlClient::open(const std::string &endpoint)
{
    // a request that nobody answered is of no use after the close, so the client does not linger
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = std::chrono::milliseconds::zero();

    // socket must open
    const Definitions::SocketStatusType openStatusType = this->socket.open(socketOptions);
    if (openStatusType != Definitions::SocketStatusType::OPENED) {
        return openStatusType;
    }

    // socket must connect, libzmq makes the connection in the background
    const Definitions::SocketStatusType connectStatusType = this->socket.connect(endpoint);
    if (connectStatusType != Definitions::SocketStatusType::CONNECTED) {
        this->socket.close();
        return connectStatusType;
    }

    // keep the endpoint
    this->endpoint = endpoint;

    // notify the user
    const std::string openedDebugMessage = "Opened the control client " + this->socket.getName()
                                           + " to " + this->endpoint;
    Utils::logDebug(openedDebugMessage);

    // client opened successfully
    return connectStatusType;
}

Definitions::RequestStatusType ControlClient::sendControlRequest(
    const ControlMessages::ControlCommandType controlCommandType,
    ControlMessages::ControlResponse &controlResponse,
    const std::chrono::milliseconds timeout)
{
    // the deadline counts from the call
    const std::chrono::milliseconds deadline = this->clock.getTime() + timeout;

    // command must be known
    if (controlCommandType == ControlMessages::ControlCommandType::UNKNOWN) {
        // warn the user
        const std::string warningMessage = "Control client " + this->socket.getName()
                                           + " can not send an unknown command";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::RequestStatusType::UNKNOWN;
    }

    // request must be built
    const ControlMessages::ControlRequest controlRequest(controlCommandType);
    const uint64_t requestId = this->nextRequestId;
    ++this->nextRequestId;
    const Envelope::Envelope envelope(Definitions::fromMessageType(
                                          Definitions::MessageType::CONTROL_REQUEST),
                                      requestId,
                                      this->clock.getWallTime(),
                                      controlRequest.getBytes());
    if (!envelope.getValid()) {
        return Definitions::RequestStatusType::UNKNOWN;
    }

    // send the empty delimiter frame that a REP expects and the envelope, without waiting
    std::vector<zmq::message_t> frames;
    frames.emplace_back();
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    const Definitions::SocketStatusType sendStatusType = this->socket.send(frames, true);
    if (sendStatusType != Definitions::SocketStatusType::SENT) {
        // warn the user
        const std::string warningMessage = "Control client " + this->socket.getName()
                                           + " can not send its request: "
                                           + std::string(
                                               Definitions::fromSocketStatusType(sendStatusType));
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::RequestStatusType::UNKNOWN;
    }

    // wait for the response of this request
    return this->receiveControlResponse(requestId, deadline, controlResponse);
}

void ControlClient::close()
{
    // closing a closed socket does nothing
    if (!this->socket.getOpened()) {
        return;
    }

    // close the socket, a closed client has no endpoint
    this->socket.close();
    this->endpoint.clear();

    // notify the user
    const std::string closedDebugMessage = "Closed the control client " + this->socket.getName();
    Utils::logDebug(closedDebugMessage);
}

std::string ControlClient::getEndpoint() const
{
    // expose the endpoint
    return this->endpoint;
}

Definitions::RequestStatusType ControlClient::receiveControlResponse(
    const uint64_t requestId,
    const std::chrono::milliseconds deadline,
    ControlMessages::ControlResponse &controlResponse)
{
    // watch the socket for the response
    Poller::Poller poller;
    const size_t socketIndex = poller.add(this->socket, Poller::PollEventType::READABLE);
    while (true) {
        // wait for the rest of the time
        const std::chrono::milliseconds pollStartTime = this->clock.getTime();
        const Poller::PollStatusType pollStatusType = poller.poll(deadline - pollStartTime);
        if (pollStatusType == Poller::PollStatusType::INTERRUPTED) {
            continue;
        }

        // poll again for the rest of the time when it ended before the deadline
        const std::chrono::milliseconds pollEndTime = this->clock.getTime();
        if (getPollEndedEarly(pollStatusType, pollStartTime, pollEndTime, deadline)) {
            continue;
        }

        // a poll that finds nothing is the end
        if (pollStatusType != Poller::PollStatusType::READY || !poller.getReadable(socketIndex)) {
            return Definitions::RequestStatusType::TIMED_OUT;
        }

        // message must arrive
        std::vector<zmq::message_t> frames;
        if (this->socket.receive(frames, true) != Definitions::SocketStatusType::RECEIVED) {
            continue;
        }

        // message must be the empty delimiter and an envelope, anything else is dropped
        if (frames.size() != 2 || frames.at(0).size() != 0) {
            continue;
        }
        Envelope::Envelope envelope;
        if (Envelope::readEnvelope(frames.at(1).data<uint8_t>(), frames.at(1).size(), envelope)
            != Definitions::MessageStatusType::DECODED) {
            continue;
        }

        // response of an earlier request that timed out is stale and dropped
        if (envelope.getRequestId() != requestId) {
            continue;
        }

        // an error response refuses the request
        if (envelope.getMessageType()
            == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE)) {
            return Definitions::RequestStatusType::REJECTED;
        }

        // any other message than a control response does not answer this request
        if (envelope.getMessageType()
            != Definitions::fromMessageType(Definitions::MessageType::CONTROL_RESPONSE)) {
            continue;
        }

        // body must be a control response
        const ControlMessages::ControlResponse receivedControlResponse(envelope.getBody().data(),
                                                                       envelope.getBody().size());
        if (!receivedControlResponse.getValid()) {
            return Definitions::RequestStatusType::REJECTED;
        }

        // expose the response
        controlResponse = receivedControlResponse;
        return Definitions::RequestStatusType::ANSWERED;
    }
}

} // namespace netcom::ControlClient
