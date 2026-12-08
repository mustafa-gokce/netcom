#include "../include/RequestClient.h"

#include <algorithm>
#include <string>
#include <utility>

#include "../../core/include/RetryReport.h"
#include "../../core/include/Settings.h"
#include "../../core/include/Utils.h"
#include "../../message/include/Envelope.h"

namespace netcom::RequestClient {

namespace {

/*
 * Get the report of a request that ended without a response at the steady time.
 */
[[nodiscard]] RetryReport::RetryReport getRetryReport(
    const uint64_t requestId,
    const PendingRequest &pendingRequest,
    const std::chrono::milliseconds currentTime,
    const Definitions::RequestStatusType requestStatusType)
{
    // collect what the request went through
    RetryReport::RetryReport retryReport;
    retryReport.requestId = requestId;
    retryReport.attemptCount = pendingRequest.attemptCount;
    retryReport.waitedTime = currentTime - pendingRequest.firstAttemptTime;
    retryReport.firstAttemptTime = pendingRequest.firstAttemptTime;
    retryReport.lastAttemptTime = pendingRequest.lastAttemptTime;
    retryReport.lastRequestStatusType = requestStatusType;
    retryReport.endpoints = pendingRequest.endpoints;

    // expose the report
    return retryReport;
}

} // namespace

RequestClient::RequestClient(Context::Context &context,
                             const Clock::Clock &clock,
                             RequestHandler::RequestHandler &requestHandler,
                             const std::string_view name,
                             const std::vector<std::string> &endpoints,
                             const uint32_t seed)
    : clock(clock)
    , requestHandler(requestHandler)
    , endpoints(endpoints)
    , retryPolicy(seed)
    , socket(context, Definitions::SocketType::DEALER, name)
    , socketOptions()
    , pendingRequests()
    , endpointIndex(0)
    , nextRequestId(1)
    , reopenCount(0)
{}

RequestClient::~RequestClient()
{
    // close the socket, the pending requests are not reported to a handler that may be gone already
    this->socket.close();
}

Definitions::SocketStatusType RequestClient::open(const SocketOptions::SocketOptions &socketOptions)
{
    // client must have a server to connect to
    if (this->endpoints.empty()) {
        // warn the user
        const std::string warningMessage = "Client " + this->socket.getName()
                                           + " has no endpoint to connect to";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::CONNECT_FAILED;
    }

    // keep the options for the reopens, what an old socket holds is of no use after its close so nothing lingers
    this->socketOptions = socketOptions;
    this->socketOptions.lingerTimeout = std::chrono::milliseconds::zero();

    // connect to the first endpoint
    this->endpointIndex = 0;
    return this->connectSocket();
}

Definitions::RequestStatusType RequestClient::sendRequest(const uint16_t messageType,
                                                          const std::vector<uint8_t> &body,
                                                          uint64_t &requestId)
{
    // client must be open
    if (!this->socket.getOpened()) {
        // warn the user
        const std::string warningMessage = "Client " + this->socket.getName()
                                           + " is not open and refuses the request";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::RequestStatusType::REJECTED;
    }

    // pending requests must not be full
    if (this->pendingRequests.size() >= Settings::MaximumPendingRequests) {
        // warn the user
        const std::string warningMessage = "Client " + this->socket.getName() + " has "
                                           + std::to_string(this->pendingRequests.size())
                                           + " requests in flight and refuses another one";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::RequestStatusType::REJECTED;
    }

    // envelope must be valid
    const uint64_t newRequestId = this->nextRequestId;
    const Envelope::Envelope envelope(messageType, newRequestId, this->clock.getWallTime(), body);
    if (!envelope.getValid()) {
        // warn the user
        const std::string warningMessage = "Client " + this->socket.getName()
                                           + " can not build its request: "
                                           + std::string(Definitions::getMessageStatusTypeText(
                                               envelope.getMessageStatusType()));
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::RequestStatusType::REJECTED;
    }

    // keep the request until its response, a report or a cancel
    PendingRequest pendingRequest;
    pendingRequest.envelopeBytes = envelope.getBytes();
    PendingRequest &keptRequest = this->pendingRequests.emplace(newRequestId, pendingRequest)
                                      .first->second;

    // first attempt must leave, a refused request is forgotten
    if (!this->sendPendingRequest(newRequestId, keptRequest)) {
        this->pendingRequests.erase(newRequestId);
        return Definitions::RequestStatusType::REJECTED;
    }

    // the request is in flight
    ++this->nextRequestId;
    requestId = newRequestId;
    return Definitions::RequestStatusType::UNKNOWN;
}

bool RequestClient::cancelRequest(const uint64_t requestId)
{
    // forget the request without a report, a response to it is dropped later
    return this->pendingRequests.erase(requestId) > 0;
}

Definitions::MessageStatusType RequestClient::onReceivedMessage(std::vector<zmq::message_t> &frames)
{
    // response must be one envelope frame
    if (frames.size() != 1) {
        // warn the user
        const std::string warningMessage = "Client " + this->socket.getName()
                                           + " dropped a message of "
                                           + std::to_string(frames.size())
                                           + " frames, a response has one";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // envelope must decode
    Envelope::Envelope envelope;
    const Definitions::MessageStatusType messageStatusType
        = Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(0).data()),
                                 frames.at(0).size(),
                                 envelope);
    if (messageStatusType != Definitions::MessageStatusType::DECODED) {
        // warn the user
        const std::string warningMessage = "Client " + this->socket.getName()
                                           + " dropped a response: "
                                           + std::string(Definitions::getMessageStatusTypeText(
                                               messageStatusType));
        Utils::logWarning(warningMessage);

        // do not proceed further
        return messageStatusType;
    }

    // response must belong to a request in flight, a late or an unknown one is dropped
    const uint64_t requestId = envelope.getRequestId();
    if (this->pendingRequests.erase(requestId) == 0) {
        // notify the user
        const std::string debugMessage = "Client " + this->socket.getName()
                                         + " dropped the response to the request "
                                         + std::to_string(requestId) + " that no one waits for";
        Utils::logDebug(debugMessage);

        // the message itself was fine
        return Definitions::MessageStatusType::DECODED;
    }

    // notify listeners about the response, the request is forgotten so the handler may send the next one
    this->requestHandler.onReceivedResponse(requestId,
                                            envelope.getMessageType(),
                                            envelope.getBody());

    // response handled successfully
    return Definitions::MessageStatusType::DECODED;
}

void RequestClient::maintain(const std::chrono::milliseconds currentTime)
{
    // find the requests past their deadline, one with a retry left waits for the delay of the policy
    bool timedOut = false;
    std::for_each(this->pendingRequests.begin(),
                  this->pendingRequests.end(),
                  [this, currentTime, &timedOut](std::pair<const uint64_t, PendingRequest> &entry) {
                      // request must wait for its response and be past its deadline
                      PendingRequest &pendingRequest = entry.second;
                      if (pendingRequest.backingOff || currentTime < pendingRequest.deadline) {
                          return;
                      }
                      timedOut = true;

                      // request without a retry left is reported below
                      const uint32_t failedAttempt = pendingRequest.attemptCount - 1;
                      if (this->retryPolicy.getExhausted(failedAttempt)) {
                          return;
                      }

                      // request waits for its next attempt
                      pendingRequest.backingOff = true;
                      pendingRequest.deadline = currentTime
                                                + this->retryPolicy.getDelay(failedAttempt);
                  });

    // a server that stays silent may be dead, so try the next one
    if (timedOut) {
        const Definitions::SocketStatusType socketStatusType = this->reopen();
        if (socketStatusType != Definitions::SocketStatusType::CONNECTED) {
            // warn the user
            const std::string warningMessage = "Client " + this->socket.getName()
                                               + " can not reopen its socket: "
                                               + std::string(Definitions::fromSocketStatusType(
                                                   socketStatusType));
            Utils::logWarning(warningMessage);
        }
    }

    // send again what waited long enough and what the old socket took with it
    std::vector<uint64_t> exhaustedRequestIds;
    std::for_each(this->pendingRequests.begin(),
                  this->pendingRequests.end(),
                  [this, currentTime, timedOut, &exhaustedRequestIds](
                      std::pair<const uint64_t, PendingRequest> &entry) {
                      // request must have waited for its delay or have been lost with the old socket
                      PendingRequest &pendingRequest = entry.second;
                      const bool delayPassed = pendingRequest.backingOff
                                               && currentTime >= pendingRequest.deadline;
                      const bool lostWithSocket = timedOut && !pendingRequest.backingOff;
                      if (!delayPassed && !lostWithSocket) {
                          return;
                      }

                      // request whose last attempt timed out or was lost has no retry left
                      if (lostWithSocket
                          && this->retryPolicy.getExhausted(pendingRequest.attemptCount - 1)) {
                          exhaustedRequestIds.push_back(entry.first);
                          return;
                      }

                      // send the next attempt, a refused send times out like a lost one
                      [[maybe_unused]] const bool sent = this->sendPendingRequest(entry.first,
                                                                                  pendingRequest);
                  });

    // forget the exhausted requests and keep their reports for the handler
    std::vector<RetryReport::RetryReport> retryReports;
    std::for_each(exhaustedRequestIds.cbegin(),
                  exhaustedRequestIds.cend(),
                  [this, currentTime, &retryReports](const uint64_t requestId) {
                      const PendingRequest &pendingRequest = this->pendingRequests.at(requestId);
                      retryReports.push_back(
                          getRetryReport(requestId,
                                         pendingRequest,
                                         currentTime,
                                         Definitions::RequestStatusType::EXHAUSTED));
                      this->pendingRequests.erase(requestId);
                  });

    // tell the handler how the exhausted requests ended, with one warning each
    std::for_each(retryReports.cbegin(),
                  retryReports.cend(),
                  [this](const RetryReport::RetryReport &retryReport) {
                      const std::string warningMessage = "Client " + this->socket.getName()
                                                         + " reports "
                                                         + RetryReport::getRetryReportText(
                                                             retryReport);
                      Utils::logWarning(warningMessage);
                      this->requestHandler.onReceivedRetryReport(retryReport);
                  });
}

void RequestClient::close()
{
    // keep the reports of the requests that the client gives up
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    std::vector<RetryReport::RetryReport> retryReports;
    std::for_each(this->pendingRequests.cbegin(),
                  this->pendingRequests.cend(),
                  [currentTime,
                   &retryReports](const std::pair<const uint64_t, PendingRequest> &entry) {
                      retryReports.push_back(
                          getRetryReport(entry.first,
                                         entry.second,
                                         currentTime,
                                         Definitions::RequestStatusType::CANCELLED));
                  });

    // forget the requests and close the socket
    this->pendingRequests.clear();
    this->socket.close();

    // tell the handler about every request that will not be answered
    std::for_each(retryReports.cbegin(),
                  retryReports.cend(),
                  [this](const RetryReport::RetryReport &retryReport) {
                      this->requestHandler.onReceivedRetryReport(retryReport);
                  });
}

Socket::Socket &RequestClient::getSocket()
{
    // expose the socket
    return this->socket;
}

std::string RequestClient::getEndpoint() const
{
    // client without an open socket is connected to nothing
    if (this->endpoints.empty() || !this->socket.getOpened()) {
        return std::string();
    }

    // expose the endpoint of the current index
    return this->endpoints.at(this->endpointIndex);
}

size_t RequestClient::getPendingCount() const
{
    // expose the number of requests in flight
    return this->pendingRequests.size();
}

uint64_t RequestClient::getReopenCount() const
{
    // expose the number of reopens
    return this->reopenCount;
}

Definitions::SocketStatusType RequestClient::reopen()
{
    // client must have a server to connect to
    if (this->endpoints.empty()) {
        return Definitions::SocketStatusType::CONNECT_FAILED;
    }

    // move on to the next endpoint of the list, the last one is followed by the first
    this->endpointIndex = (this->endpointIndex + 1) % this->endpoints.size();
    ++this->reopenCount;

    // notify the user
    const std::string debugMessage = "Client " + this->socket.getName() + " reopens its socket on "
                                     + this->endpoints.at(this->endpointIndex);
    Utils::logDebug(debugMessage);

    // open closes the old socket first
    return this->connectSocket();
}

Definitions::SocketStatusType RequestClient::connectSocket()
{
    // open the socket with the options of the client
    const Definitions::SocketStatusType openStatusType = this->socket.open(this->socketOptions);
    if (openStatusType != Definitions::SocketStatusType::OPENED) {
        return openStatusType;
    }

    // endpoint must be one that libzmq takes, a socket without a connection stays closed
    const Definitions::SocketStatusType connectStatusType = this->socket.connect(
        this->endpoints.at(this->endpointIndex));
    if (connectStatusType != Definitions::SocketStatusType::CONNECTED) {
        this->socket.close();
        return connectStatusType;
    }

    // libzmq makes the connection and retries it in the background
    return connectStatusType;
}

bool RequestClient::sendPendingRequest(const uint64_t requestId, PendingRequest &pendingRequest)
{
    // send a copy of the envelope, the request id stays the same in every attempt
    std::vector<zmq::message_t> frames;
    frames.emplace_back(pendingRequest.envelopeBytes.data(), pendingRequest.envelopeBytes.size());
    const Definitions::SocketStatusType socketStatusType = this->socket.send(frames, true);

    // count the attempt even when the send fails, so a request in flight whose sends keep failing ends in a report
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    const std::string endpoint = this->endpoints.at(this->endpointIndex);
    if (pendingRequest.attemptCount == 0) {
        pendingRequest.firstAttemptTime = currentTime;
    }
    ++pendingRequest.attemptCount;
    pendingRequest.lastAttemptTime = currentTime;
    pendingRequest.deadline = currentTime + Settings::REQUEST_TIMEOUT_MSEC;
    pendingRequest.backingOff = false;
    pendingRequest.endpoints.push_back(endpoint);

    // socket must have taken the attempt
    if (socketStatusType != Definitions::SocketStatusType::SENT) {
        // warn the user
        const std::string warningMessage = "Client " + this->socket.getName()
                                           + " can not send the request "
                                           + std::to_string(requestId) + " as attempt "
                                           + std::to_string(pendingRequest.attemptCount) + " to "
                                           + endpoint + ": "
                                           + std::string(
                                               Definitions::fromSocketStatusType(socketStatusType));
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // notify the user
    const std::string debugMessage = "Client " + this->socket.getName() + " sent the request "
                                     + std::to_string(requestId) + " as attempt "
                                     + std::to_string(pendingRequest.attemptCount) + " to "
                                     + endpoint;
    Utils::logDebug(debugMessage);

    // attempt sent successfully
    return true;
}

} // namespace netcom::RequestClient
