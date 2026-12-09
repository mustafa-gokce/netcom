#include "../include/RouterServer.h"

#include <string>

#include "../../core/include/Endpoint.h"
#include "../../core/include/Settings.h"
#include "../../core/include/Utils.h"
#include "../../message/include/ControlMessages.h"
#include "../../message/include/Envelope.h"

namespace netcom::RouterServer {

namespace {

/*
 * Get the bytes of a frame.
 */
[[nodiscard]] std::vector<uint8_t> getFrameBytes(const zmq::message_t &frame)
{
    // expose a copy of the bytes
    const uint8_t *data = static_cast<const uint8_t *>(frame.data());
    return std::vector<uint8_t>(data, data + frame.size());
}

} // namespace

RouterServer::RouterServer(Context::Context &context,
                           const Clock::Clock &clock,
                           ServerHandler::ServerHandler &serverHandler,
                           const std::string_view name)
    : context(context)
    , clock(clock)
    , serverHandler(serverHandler)
    , socket(context, Definitions::SocketType::ROUTER, name)
    , peerStates()
    , requestCount(0)
    , rejectedCount(0)
    , unroutableCount(0)
{}

RouterServer::~RouterServer()
{
    // close the socket
    this->socket.close();
}

Definitions::SocketStatusType RouterServer::open(const std::string &endpoint,
                                                 const SocketOptions::SocketOptions &socketOptions)
{
    // a response to a peer that left must fail loudly
    SocketOptions::SocketOptions routerOptions = socketOptions;
    routerOptions.routerMandatory = true;

    // open the socket in the calling thread
    const Definitions::SocketStatusType openStatusType = this->socket.open(routerOptions);
    if (openStatusType != Definitions::SocketStatusType::OPENED) {
        return openStatusType;
    }

    // bind the endpoint
    return this->socket.bind(endpoint);
}

Definitions::MessageStatusType RouterServer::onReceivedMessage(std::vector<zmq::message_t> &frames)
{
    // message must hold at least the routing id and one more frame
    if (frames.size() < 2) {
        // warn the user
        const std::string warningMessage = "Server " + this->socket.getName()
                                           + " dropped a message of "
                                           + std::to_string(frames.size())
                                           + " frames without a request";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // peer must be known, a new one gets a full bucket of requests
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    const std::vector<uint8_t> routingId = getFrameBytes(frames.at(0));
    PeerState &peerState = this->peerStates[routingId];
    if (peerState.rateLimiter == nullptr) {
        peerState.rateLimiter.reset(new RateLimiter::RateLimiter(Settings::MAXIMUM_PEER_BURST_COUNT,
                                                                 Settings::PEER_REFILL_PERIOD_MSEC));
    }
    peerState.lastSeenTime = currentTime;

    // a REQ peer puts an empty delimiter in front of the envelope and needs it back in the response
    const bool delimiterFollows = frames.size() == 3 && frames.at(1).empty();
    peerState.delimited = delimiterFollows;

    // envelope is the last frame, a refusal carries its request id when it decodes
    const zmq::message_t &envelopeFrame = frames.back();
    Envelope::Envelope envelope;
    const Definitions::MessageStatusType messageStatusType
        = Envelope::readEnvelope(static_cast<const uint8_t *>(envelopeFrame.data()),
                                 envelopeFrame.size(),
                                 envelope);
    const uint64_t requestId = messageStatusType == Definitions::MessageStatusType::DECODED
                                   ? envelope.getRequestId()
                                   : 0;

    // peer must not send faster than its bucket refills, every message takes a token
    if (!peerState.rateLimiter->getAllowed(currentTime)) {
        ++this->rejectedCount;
        [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
            = this->sendErrorResponse(routingId, Definitions::MessageStatusType::BUSY, requestId);
        return Definitions::MessageStatusType::BUSY;
    }

    // request must be one envelope frame, behind an empty delimiter for a REQ peer
    if (frames.size() != 2 && !delimiterFollows) {
        // warn the user
        const std::string warningMessage = "Server " + this->socket.getName()
                                           + " dropped a request of "
                                           + std::to_string(frames.size() - 1)
                                           + " frames from the peer "
                                           + Utils::getHexText(routingId.data(), routingId.size())
                                           + ", a request is one envelope frame";
        Utils::logWarning(warningMessage);

        // tell the peer and do not proceed further
        [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
            = this->sendErrorResponse(routingId,
                                      Definitions::MessageStatusType::MALFORMED_PAYLOAD,
                                      0);
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // envelope must decode
    if (messageStatusType != Definitions::MessageStatusType::DECODED) {
        // warn the user
        const std::string warningMessage = "Server " + this->socket.getName()
                                           + " dropped a malformed request from the peer "
                                           + Utils::getHexText(routingId.data(), routingId.size())
                                           + ": "
                                           + std::string(Definitions::getMessageStatusTypeText(
                                               messageStatusType));
        Utils::logWarning(warningMessage);

        // tell the peer and do not proceed further
        [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
            = this->sendErrorResponse(routingId, messageStatusType, 0);
        return messageStatusType;
    }

    // peer must not wait for too many responses
    if (peerState.pendingCount >= Settings::MaximumPendingRequests) {
        ++this->rejectedCount;
        [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
            = this->sendErrorResponse(routingId, Definitions::MessageStatusType::BUSY, requestId);
        return Definitions::MessageStatusType::BUSY;
    }

    // hand the request to the handler, the property proves the peer only with ZAP
    ServerHandler::PeerRequest peerRequest;
    peerRequest.routingId = routingId;
    peerRequest.envelope = envelope;
    peerRequest.userId = Socket::getMessageProperty(envelopeFrame, Definitions::USER_ID_PROPERTY);
    ++peerState.pendingCount;
    ++this->requestCount;
    std::vector<uint8_t> response;
    const Definitions::MessageStatusType handlerStatusType
        = this->serverHandler.onReceivedRequest(peerRequest, response);

    // handler that answers later keeps the request pending, the peer may have left in the meantime
    if (handlerStatusType == Definitions::MessageStatusType::DECODED && response.empty()) {
        return handlerStatusType;
    }

    // request ends here, so its place is free again
    const std::map<std::vector<uint8_t>, PeerState>::iterator iterator = this->peerStates.find(
        routingId);
    if (iterator != this->peerStates.end() && iterator->second.pendingCount > 0) {
        --iterator->second.pendingCount;
    }

    // send the response or the refusal
    if (handlerStatusType == Definitions::MessageStatusType::DECODED) {
        [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
            = this->sendEnvelope(routingId, response);
    } else {
        [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
            = this->sendErrorResponse(routingId, handlerStatusType, requestId);
    }

    // expose how the handler decided
    return handlerStatusType;
}

Definitions::SocketStatusType RouterServer::sendResponse(const std::vector<uint8_t> &routingId,
                                                         const std::vector<uint8_t> &response)
{
    // the request is answered, the peer may have left already
    const std::map<std::vector<uint8_t>, PeerState>::iterator iterator = this->peerStates.find(
        routingId);
    if (iterator != this->peerStates.end() && iterator->second.pendingCount > 0) {
        --iterator->second.pendingCount;
    }

    // send the response
    return this->sendEnvelope(routingId, response);
}

void RouterServer::maintain(const std::chrono::milliseconds currentTime)
{
    // forget the peers that are silent and wait for nothing
    std::map<std::vector<uint8_t>, PeerState>::iterator iterator = this->peerStates.begin();
    while (iterator != this->peerStates.end()) {
        // peer must be silent for the deactivation period
        const bool silent = currentTime - iterator->second.lastSeenTime
                            >= Settings::PEER_DEACTIVATION_PERIOD_MSEC;
        if (silent && iterator->second.pendingCount == 0) {
            iterator = this->peerStates.erase(iterator);
        } else {
            ++iterator;
        }
    }
}

void RouterServer::close()
{
    // free an in-process endpoint before the socket closes, libzmq frees it only a moment after the close otherwise
    const std::string endpoint = this->socket.getLastEndpoint();
    if (Endpoint::isInprocEndpoint(endpoint) && !this->context.getShutDown()) {
        [[maybe_unused]] const Definitions::SocketStatusType unbindStatusType = this->socket.unbind(
            endpoint);
    }

    // close the socket, a peer that comes back after a reopen is a new peer
    this->socket.close();
    this->peerStates.clear();
}

Socket::Socket &RouterServer::getSocket()
{
    // expose the socket
    return this->socket;
}

std::string RouterServer::getEndpoint() const
{
    // expose the bound endpoint
    return this->socket.getLastEndpoint();
}

size_t RouterServer::getPeerCount() const
{
    // expose the number of peers
    return this->peerStates.size();
}

uint64_t RouterServer::getRequestCount() const
{
    // expose the number of handled requests
    return this->requestCount;
}

uint64_t RouterServer::getRejectedCount() const
{
    // expose the number of refused requests
    return this->rejectedCount;
}

uint64_t RouterServer::getUnroutableCount() const
{
    // expose the number of responses to peers that left
    return this->unroutableCount;
}

Definitions::SocketStatusType RouterServer::sendEnvelope(const std::vector<uint8_t> &routingId,
                                                         const std::vector<uint8_t> &envelopeBytes)
{
    // peer decides the frame shape, a REQ peer needs its empty delimiter back
    const std::map<std::vector<uint8_t>, PeerState>::const_iterator iterator = this->peerStates.find(
        routingId);
    const bool delimited = iterator != this->peerStates.cend() && iterator->second.delimited;

    // build the frames
    std::vector<zmq::message_t> frames;
    frames.emplace_back(routingId.data(), routingId.size());
    if (delimited) {
        frames.emplace_back();
    }
    frames.emplace_back(envelopeBytes.data(), envelopeBytes.size());

    // send without waiting, a slow peer must not block the others
    const Definitions::SocketStatusType socketStatusType = this->socket.send(frames, true);

    // peer must still be connected, a response to one that libzmq knows has left is counted
    if (socketStatusType == Definitions::SocketStatusType::UNROUTABLE) {
        // count the response and forget the peer
        ++this->unroutableCount;
        this->peerStates.erase(routingId);

        // notify the user
        const std::string debugMessage = "Server " + this->socket.getName()
                                         + " counted a response to the peer "
                                         + Utils::getHexText(routingId.data(), routingId.size())
                                         + " that left as unroutable";
        Utils::logDebug(debugMessage);

        // do not proceed further
        return socketStatusType;
    }

    // peer must read its responses, a full queue drops the response
    if (socketStatusType == Definitions::SocketStatusType::WOULD_BLOCK) {
        // warn the user
        const std::string warningMessage = "Server " + this->socket.getName()
                                           + " dropped a response, the queue of the peer "
                                           + Utils::getHexText(routingId.data(), routingId.size())
                                           + " is full";
        Utils::logWarning(warningMessage);
    }

    // expose how the send ended
    return socketStatusType;
}

Definitions::SocketStatusType RouterServer::sendErrorResponse(
    const std::vector<uint8_t> &routingId,
    const Definitions::MessageStatusType messageStatusType,
    const uint64_t requestId)
{
    // build the error response and its envelope
    const ControlMessages::ErrorResponse errorResponse(messageStatusType, requestId);
    const Envelope::Envelope envelope(Definitions::fromMessageType(
                                          Definitions::MessageType::ERROR_RESPONSE),
                                      requestId,
                                      this->clock.getWallTime(),
                                      errorResponse.getBytes());

    // envelope must be valid
    if (!envelope.getValid()) {
        // warn the user
        const std::string warningMessage = "Server " + this->socket.getName()
                                           + " can not build an error response";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::SEND_FAILED;
    }

    // send the envelope
    return this->sendEnvelope(routingId, envelope.getBytes());
}

} // namespace netcom::RouterServer
