#ifndef NETCOM_ZAP_HANDLER_H
#define NETCOM_ZAP_HANDLER_H

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <zmq.hpp>

#include "../../core/include/Clock.h"
#include "../../transport/include/Context.h"
#include "../../transport/include/GenericWorker.h"
#include "../../transport/include/Reactor.h"
#include "../../transport/include/Socket.h"
#include "../include/AccessPolicy.h"

namespace netcom::ZapHandler {

/*
 * Read the frames of a ZAP 1.0 request into its request id and the fields of the decision.
 * Get false for another version, a missing frame or credentials that do not fit the mechanism.
 */
[[nodiscard]] bool readZapRequest(const std::vector<zmq::message_t> &frames,
                                  std::string &requestId,
                                  AccessPolicy::ZapRequest &zapRequest);

/*
 * Get the frames of a ZAP 1.0 reply with the status, its text and the user id of an allowed peer.
 */
[[nodiscard]] std::vector<zmq::message_t> getZapReplyFrames(const std::string &requestId,
                                                            AccessPolicy::ZapStatusType zapStatusType,
                                                            const std::string &userId);

class ZapHandler final : public GenericWorker::GenericWorker
{
public:
    /*
     * ZAP handler of a context in a thread of its own, bound to inproc://zeromq.zap.01.
     * Start it before any secured socket binds; without it a CURVE server lets in every client that knows its key.
     * It names an allowed peer by its user id and logs every denial with the CURVE client key or the PLAIN user.
     * It never authorises subscriptions, a ZeroMQ subscription is not an authorisation.
     */
    explicit ZapHandler(Context::Context &context,
                        const Clock::Clock &clock,
                        const AccessPolicy::AccessPolicy &accessPolicy);
    ~ZapHandler() final;

    // delete copy constructor and copy assignment operator
    ZapHandler(const ZapHandler &) = delete;
    ZapHandler &operator=(const ZapHandler &) = delete;

    // delete move constructor and move assignment operator
    ZapHandler(ZapHandler &&) = delete;
    ZapHandler &operator=(ZapHandler &&) = delete;

public:
    /*
     * Replace the access policy, the next request is decided by the new one (added in L092).
     */
    void reloadAccessPolicy(const AccessPolicy::AccessPolicy &accessPolicy);

public:
    /*
     * Get the number of allowed requests.
     */
    [[nodiscard]] uint64_t getAllowedCount() const;

    /*
     * Get the number of denied requests.
     */
    [[nodiscard]] uint64_t getDeniedCount() const;

    /*
     * Get the number of requests that the handler cannot serve.
     */
    [[nodiscard]] uint64_t getMalformedCount() const;

protected:
    /*
     * Open and bind the ZAP socket in the thread of the handler.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the ZAP socket in the thread of the handler.
     */
    void closeSockets() final;

    /*
     * Decide a ZAP request and send the reply.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Check the timers, the handler has none.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Send the reply frames of a request on the ZAP socket, REP stalls without its reply.
     */
    void sendZapReply(const std::string &requestId,
                      AccessPolicy::ZapStatusType zapStatusType,
                      const std::string &userId);

private:
    Socket::Socket zapSocket;                // REP socket of the ZAP requests
    mutable std::mutex accessPolicyMutex;    // lock of the access policy
    AccessPolicy::AccessPolicy accessPolicy; // decision table of the requests
    std::atomic<uint64_t> allowedCount;      // allowed requests
    std::atomic<uint64_t> deniedCount;       // denied requests
    std::atomic<uint64_t> malformedCount;    // requests that the handler cannot serve
};

} // namespace netcom::ZapHandler

#endif // NETCOM_ZAP_HANDLER_H
