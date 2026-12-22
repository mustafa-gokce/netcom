#include "../include/ZapHandler.h"

#include <string>
#include <string_view>

#include "../../core/include/Definitions.h"
#include "../../core/include/Endpoint.h"
#include "../../core/include/Settings.h"
#include "../../core/include/Utils.h"
#include "../include/CurveKeys.h"

namespace netcom::ZapHandler {

namespace {

/*
 * Get the text of a frame, its bytes are not a C string.
 */
[[nodiscard]] std::string getFrameText(const zmq::message_t &frame)
{
    // copy the bytes of the frame
    return std::string(frame.data<char>(), frame.size());
}

/*
 * Get the status text of a ZAP reply.
 */
[[nodiscard]] std::string getStatusText(const AccessPolicy::ZapStatusType zapStatusType)
{
    // name the status for the log of libzmq
    switch (zapStatusType) {
    case AccessPolicy::ZapStatusType::SUCCESS: {
        return "OK";
    }
    case AccessPolicy::ZapStatusType::TEMPORARY_ERROR: {
        return "Temporary error";
    }
    case AccessPolicy::ZapStatusType::FAILURE: {
        return "Access denied";
    }
    case AccessPolicy::ZapStatusType::INTERNAL_ERROR:
    case AccessPolicy::ZapStatusType::UNKNOWN:
    default: {
        return "Internal error";
    }
    }
}

/*
 * Get the credential of a request that a denial names: the public key of a CURVE client or the user of PLAIN.
 * The password is never part of it.
 */
[[nodiscard]] std::string getCredentialText(const AccessPolicy::ZapRequest &zapRequest)
{
    // name the client key of CURVE
    if (zapRequest.mechanismType == Definitions::MechanismType::CURVE) {
        return ", client key " + zapRequest.clientPublicKey;
    }

    // name the user of PLAIN
    if (zapRequest.mechanismType == Definitions::MechanismType::PLAIN) {
        return ", user " + zapRequest.userName;
    }

    // NULL has no credential
    return std::string();
}

} // namespace

bool readZapRequest(const std::vector<zmq::message_t> &frames,
                    std::string &requestId,
                    AccessPolicy::ZapRequest &zapRequest)
{
    // name the frames, the credentials follow the mechanism
    static constexpr size_t versionIndex = 0;
    static constexpr size_t requestIdIndex = 1;
    static constexpr size_t domainIndex = 2;
    static constexpr size_t addressIndex = 3;
    static constexpr size_t mechanismIndex = 5;
    static constexpr size_t credentialsIndex = 6;
    static constexpr size_t plainCredentialCount = 2;
    static constexpr std::string_view nullMechanism = "NULL";
    static constexpr std::string_view plainMechanism = "PLAIN";
    static constexpr std::string_view curveMechanism = "CURVE";

    // start with nothing, a request that is refused leaves no half read fields
    requestId.clear();
    zapRequest = AccessPolicy::ZapRequest();

    // request must have the fixed frames, the request id is kept for the reply whatever follows
    if (frames.size() <= requestIdIndex) {
        return false;
    }
    requestId = getFrameText(frames.at(requestIdIndex));
    if (frames.size() <= mechanismIndex) {
        return false;
    }

    // version must be the one that netcom speaks
    if (getFrameText(frames.at(versionIndex)) != Definitions::ZAP_VERSION) {
        return false;
    }

    // read the fields that every mechanism has, the frame at index 4 holds the routing id, which is not used
    AccessPolicy::ZapRequest readRequest;
    readRequest.domain = getFrameText(frames.at(domainIndex));
    readRequest.address = getFrameText(frames.at(addressIndex));
    const std::string mechanism = getFrameText(frames.at(mechanismIndex));
    const size_t credentialCount = frames.size() - credentialsIndex;

    // the credentials must fit the mechanism
    if (mechanism == nullMechanism) {
        // NULL has no credentials
        if (credentialCount != 0) {
            return false;
        }
        readRequest.mechanismType = Definitions::MechanismType::NONE;
    } else if (mechanism == plainMechanism) {
        // PLAIN has a user name and a password
        if (credentialCount != plainCredentialCount) {
            return false;
        }
        readRequest.mechanismType = Definitions::MechanismType::PLAIN;
        readRequest.userName = getFrameText(frames.at(credentialsIndex));
        readRequest.password = getFrameText(frames.at(credentialsIndex + 1));
    } else if (mechanism == curveMechanism) {
        // CURVE has the 32 bytes of the client key
        if (credentialCount != 1
            || frames.at(credentialsIndex).size() != Definitions::CURVE_KEY_SIZE) {
            return false;
        }
        const uint8_t *keyData = frames.at(credentialsIndex).data<uint8_t>();
        const std::vector<uint8_t> keyBytes(keyData, keyData + Definitions::CURVE_KEY_SIZE);
        if (CurveKeys::getZ85Text(keyBytes, readRequest.clientPublicKey)
            != CurveKeys::KeyStatusType::VALID) {
            return false;
        }
        readRequest.mechanismType = Definitions::MechanismType::CURVE;
    } else {
        // GSSAPI and every other mechanism are not served
        return false;
    }

    // expose the request
    zapRequest = readRequest;
    return true;
}

std::vector<zmq::message_t> getZapReplyFrames(const std::string &requestId,
                                              const AccessPolicy::ZapStatusType zapStatusType,
                                              const std::string &userId)
{
    // build the six frames of a ZAP 1.0 reply
    const std::string version(Definitions::ZAP_VERSION);
    const std::string statusCode = std::to_string(AccessPolicy::fromZapStatusType(zapStatusType));
    const std::string statusText = getStatusText(zapStatusType);
    std::vector<zmq::message_t> frames;
    frames.emplace_back(version.data(), version.size());
    frames.emplace_back(requestId.data(), requestId.size());
    frames.emplace_back(statusCode.data(), statusCode.size());
    frames.emplace_back(statusText.data(), statusText.size());
    frames.emplace_back(userId.data(), userId.size());
    frames.emplace_back();

    // expose the frames, the metadata frame is empty
    return frames;
}

ZapHandler::ZapHandler(Context::Context &context,
                       const Clock::Clock &clock,
                       const AccessPolicy::AccessPolicy &accessPolicy)
    : GenericWorker::GenericWorker(context, clock, "zap")
    , zapSocket(context, Definitions::SocketType::REP, "zap")
    , accessPolicyMutex()
    , accessPolicy(accessPolicy)
    , allowedCount(0)
    , deniedCount(0)
    , malformedCount(0)
{}

ZapHandler::~ZapHandler()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

void ZapHandler::reloadAccessPolicy(const AccessPolicy::AccessPolicy &accessPolicy)
{
    // replace the table under the lock, the next request is decided by the new one
    {
        const std::lock_guard<std::mutex> locker(this->accessPolicyMutex);
        this->accessPolicy = accessPolicy;
    }

    // notify the user
    const std::string reloadedDebugMessage = "Reloaded the access policy of the ZAP handler";
    Utils::logDebug(reloadedDebugMessage);
}

uint64_t ZapHandler::getAllowedCount() const
{
    // expose the number of allowed requests
    return this->allowedCount;
}

uint64_t ZapHandler::getDeniedCount() const
{
    // expose the number of denied requests
    return this->deniedCount;
}

uint64_t ZapHandler::getMalformedCount() const
{
    // expose the number of malformed requests
    return this->malformedCount;
}

bool ZapHandler::openSockets(Reactor::Reactor &reactor)
{
    // a reply that nobody reads is of no use after the close, so the socket does not linger
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = std::chrono::milliseconds::zero();

    // socket must open in this thread
    if (this->zapSocket.open(socketOptions) != Definitions::SocketStatusType::OPENED) {
        return false;
    }

    // socket must bind, a second handler of the context fails here
    const std::string zapEndpoint = Endpoint::getInprocEndpoint(Definitions::ZAP_ENDPOINT_NAME);
    if (this->zapSocket.bind(zapEndpoint) != Definitions::SocketStatusType::BOUND) {
        this->zapSocket.close();
        return false;
    }

    // watch the socket
    [[maybe_unused]] const size_t socketIndex = reactor.addSocket(this->zapSocket);

    // a build with a smaller frame count drops longer requests, answered with 500 only if the reply of six frames fits
    static constexpr size_t zapRequestFrameCount = 8;
    if (Settings::MaximumFrameCount < zapRequestFrameCount) {
        // warn the user
        const std::string warningMessage = "ZAP handler refuses every request of more than "
                                           + std::to_string(Settings::MaximumFrameCount)
                                           + " frames, the maximum frame count of this build";
        Utils::logWarning(warningMessage);
    }

    // notify the user
    const std::string startedDebugMessage = "ZAP handler listens on " + zapEndpoint;
    Utils::logDebug(startedDebugMessage);

    // sockets opened successfully
    return true;
}

void ZapHandler::closeSockets()
{
    // unbind an open socket, libzmq frees the endpoint only a moment after the close otherwise
    if (this->zapSocket.getOpened() && !this->getContext().getShutDown()) {
        [[maybe_unused]] const Definitions::SocketStatusType unbindStatusType
            = this->zapSocket.unbind(Endpoint::getInprocEndpoint(Definitions::ZAP_ENDPOINT_NAME));
    }

    // close the socket in the thread that opened it
    this->zapSocket.close();
}

void ZapHandler::onReceivedMessage([[maybe_unused]] const size_t socketIndex,
                                   std::vector<zmq::message_t> &frames)
{
    // request must be ZAP 1.0, a REP socket stalls without a reply so a malformed one gets an error status
    std::string requestId;
    AccessPolicy::ZapRequest zapRequest;
    if (!readZapRequest(frames, requestId, zapRequest)) {
        // warn the user
        const std::string warningMessage = "ZAP handler received a request it cannot serve, of "
                                           + std::to_string(frames.size()) + " frames";
        Utils::logWarning(warningMessage);

        // count the request
        ++this->malformedCount;

        // answer anyway, libzmq ends a NULL, PLAIN or CURVE handshake on a status other than 200
        this->sendZapReply(requestId, AccessPolicy::ZapStatusType::INTERNAL_ERROR, std::string());
        return;
    }

    // decide under the lock, a reload waits for the decision and no socket call runs under the lock
    std::string userId;
    AccessPolicy::ZapStatusType zapStatusType = AccessPolicy::ZapStatusType::UNKNOWN;
    {
        const std::lock_guard<std::mutex> locker(this->accessPolicyMutex);
        zapStatusType = this->accessPolicy.decide(zapRequest, userId);
    }

    // count the decision and log a denial with the credential of the client, never with a password
    if (zapStatusType == AccessPolicy::ZapStatusType::SUCCESS) {
        ++this->allowedCount;
    } else {
        // warn the user, before the count so that a reader of the count finds the log line
        const std::string warningMessage
            = "ZAP handler denied a "
              + std::string(Definitions::fromMechanismType(zapRequest.mechanismType))
              + " peer of the domain \"" + zapRequest.domain + "\" at " + zapRequest.address
              + " with " + std::string(AccessPolicy::getZapStatusTypeText(zapStatusType))
              + getCredentialText(zapRequest);
        Utils::logWarning(warningMessage);
        ++this->deniedCount;
    }

    // send the reply
    this->sendZapReply(requestId, zapStatusType, userId);
}

void ZapHandler::maintain([[maybe_unused]] const std::chrono::milliseconds currentTime)
{
    // the handler has no timers
}

void ZapHandler::sendZapReply(const std::string &requestId,
                              const AccessPolicy::ZapStatusType zapStatusType,
                              const std::string &userId)
{
    // send the reply, a blocking send on a REP socket does not wait for a peer that is gone
    std::vector<zmq::message_t> replyFrames = getZapReplyFrames(requestId, zapStatusType, userId);
    const Definitions::SocketStatusType sendStatusType = this->zapSocket.send(replyFrames, false);
    if (sendStatusType != Definitions::SocketStatusType::SENT
        && sendStatusType != Definitions::SocketStatusType::TERMINATED) {
        // warn the user
        const std::string warningMessage = "ZAP handler can not send its reply: "
                                           + std::string(
                                               Definitions::fromSocketStatusType(sendStatusType));
        Utils::logWarning(warningMessage);
    }
}

} // namespace netcom::ZapHandler
