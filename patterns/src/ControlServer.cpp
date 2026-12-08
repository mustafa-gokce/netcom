#include "../include/ControlServer.h"

#include <string>

#include "../../core/include/Utils.h"
#include "../../message/include/ControlMessages.h"
#include "../../message/include/Envelope.h"

namespace netcom::ControlServer {

ControlServer::ControlServer(Context::Context &context,
                             const Clock::Clock &clock,
                             ControlHandler::ControlHandler &controlHandler,
                             const std::string_view name)
    : clock(clock)
    , controlHandler(controlHandler)
    , socket(context, Definitions::SocketType::REP, name)
    , requestCount(0)
{}

ControlServer::~ControlServer()
{
    // invoke clean up procedure
    this->close();
}

Definitions::SocketStatusType ControlServer::open(const std::string &endpoint)
{
    // notify the user
    const std::string startingDebugMessage = "Starting the control server "
                                             + this->socket.getName();
    Utils::logDebug(startingDebugMessage);

    // socket must open, its default linger gives a STOP reply up to a second to leave after the close
    const Definitions::SocketStatusType openStatusType = this->socket.open();
    if (openStatusType != Definitions::SocketStatusType::OPENED) {
        return openStatusType;
    }

    // socket must bind
    const Definitions::SocketStatusType bindStatusType = this->socket.bind(endpoint);
    if (bindStatusType != Definitions::SocketStatusType::BOUND) {
        this->socket.close();
        return bindStatusType;
    }

    // notify the user
    const std::string startedDebugMessage = "Started the control server " + this->socket.getName()
                                            + " on " + this->socket.getLastEndpoint();
    Utils::logDebug(startedDebugMessage);

    // server opened successfully
    return bindStatusType;
}

Definitions::MessageStatusType ControlServer::onReceivedMessage(std::vector<zmq::message_t> &frames)
{
    // request must be one envelope frame, the REP socket stripped the empty delimiter
    if (frames.size() != 1) {
        // warn the user
        const std::string warningMessage = "Control server " + this->socket.getName()
                                           + " received a request of "
                                           + std::to_string(frames.size()) + " frames";
        Utils::logWarning(warningMessage);

        // answer anyway, a REP socket that does not reply stalls
        return this->sendErrorResponse(Definitions::MessageStatusType::MALFORMED_PAYLOAD, 0);
    }

    // frame must be an envelope
    Envelope::Envelope envelope;
    const Definitions::MessageStatusType envelopeStatusType
        = Envelope::readEnvelope(frames.at(0).data<uint8_t>(), frames.at(0).size(), envelope);
    if (envelopeStatusType != Definitions::MessageStatusType::DECODED) {
        return this->sendErrorResponse(envelopeStatusType, 0);
    }

    // envelope must carry a control request
    const uint64_t requestId = envelope.getRequestId();
    if (envelope.getMessageType()
        != Definitions::fromMessageType(Definitions::MessageType::CONTROL_REQUEST)) {
        return this->sendErrorResponse(Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE,
                                       requestId);
    }

    // body must be a control request of a known command
    const ControlMessages::ControlRequest controlRequest(envelope.getBody().data(),
                                                         envelope.getBody().size());
    if (!controlRequest.getValid()) {
        return this->sendErrorResponse(controlRequest.getMessageStatusType(), requestId);
    }
    if (controlRequest.getControlCommandType() == ControlMessages::ControlCommandType::UNKNOWN) {
        return this->sendErrorResponse(Definitions::MessageStatusType::MALFORMED_PAYLOAD, requestId);
    }

    // notify listeners about the control request
    ControlMessages::ControlResponse controlResponse;
    this->controlHandler.onReceivedControlRequest(controlRequest, controlResponse);

    // handler must have filled the response
    if (!controlResponse.getValid()) {
        // warn the user
        const std::string warningMessage = "Control server " + this->socket.getName()
                                           + " got no response of its handler for "
                                           + std::string(ControlMessages::getControlCommandTypeText(
                                               controlRequest.getControlCommandType()));
        Utils::logWarning(warningMessage);

        // answer anyway, a REP socket that does not reply stalls
        return this->sendErrorResponse(Definitions::MessageStatusType::BUSY, requestId);
    }

    // response must fit into an envelope
    const Envelope::Envelope responseEnvelope(Definitions::fromMessageType(
                                                  Definitions::MessageType::CONTROL_RESPONSE),
                                              requestId,
                                              this->clock.getWallTime(),
                                              controlResponse.getBytes());
    if (!responseEnvelope.getValid()) {
        // warn the user
        const std::string warningMessage = "Control server " + this->socket.getName()
                                           + " can not send a response of "
                                           + std::to_string(controlResponse.getBytes().size())
                                           + " bytes";
        Utils::logWarning(warningMessage);

        // answer anyway, a short error response takes the place of the response
        return this->sendErrorResponse(Definitions::MessageStatusType::TOO_LARGE, requestId);
    }

    // send the response with the request id of the request
    if (this->sendReply(responseEnvelope) == Definitions::SocketStatusType::SENT) {
        ++this->requestCount;
    }

    // request handled, a failed send only warns in sendReply
    return Definitions::MessageStatusType::DECODED;
}

void ControlServer::close()
{
    // closing a closed socket does nothing
    if (!this->socket.getOpened()) {
        return;
    }

    // notify the user
    const std::string closingDebugMessage = "Closing the control server " + this->socket.getName();
    Utils::logDebug(closingDebugMessage);

    // close the socket
    this->socket.close();

    // notify the user
    const std::string closedDebugMessage = "Closed the control server " + this->socket.getName();
    Utils::logDebug(closedDebugMessage);
}

Socket::Socket &ControlServer::getSocket()
{
    // expose the socket
    return this->socket;
}

std::string ControlServer::getEndpoint() const
{
    // expose the endpoint of the socket
    return this->socket.getLastEndpoint();
}

uint64_t ControlServer::getRequestCount() const
{
    // expose the number of answered requests
    return this->requestCount;
}

Definitions::SocketStatusType ControlServer::sendReply(const Envelope::Envelope &envelope)
{
    // send the one frame
    std::vector<zmq::message_t> frames;
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    const Definitions::SocketStatusType sendStatusType = this->socket.send(frames, false);
    if (sendStatusType != Definitions::SocketStatusType::SENT) {
        // warn the user
        const std::string warningMessage = "Control server " + this->socket.getName()
                                           + " can not send its reply: "
                                           + std::string(
                                               Definitions::fromSocketStatusType(sendStatusType));
        Utils::logWarning(warningMessage);
    }

    // expose the result
    return sendStatusType;
}

Definitions::MessageStatusType ControlServer::sendErrorResponse(
    const Definitions::MessageStatusType refusedMessageStatusType, const uint64_t requestId)
{
    // build the error response with the request id of the refused request, it always fits
    const ControlMessages::ErrorResponse errorResponse(refusedMessageStatusType, requestId);
    const Envelope::Envelope envelope(Definitions::fromMessageType(
                                          Definitions::MessageType::ERROR_RESPONSE),
                                      requestId,
                                      this->clock.getWallTime(),
                                      errorResponse.getBytes());

    // send the error response
    [[maybe_unused]] const Definitions::SocketStatusType sendStatusType = this->sendReply(envelope);

    // expose the reason of the refusal
    return refusedMessageStatusType;
}

} // namespace netcom::ControlServer
