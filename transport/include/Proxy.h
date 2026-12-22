#ifndef NETCOM_PROXY_H
#define NETCOM_PROXY_H

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../core/include/Clock.h"
#include "../../core/include/Definitions.h"
#include "../include/Context.h"
#include "../include/GenericWorker.h"
#include "../include/Reactor.h"
#include "../include/Socket.h"

namespace netcom::Proxy {

/*
 * Proxy command type, the commands of the control socket of zmq_proxy_steerable.
 */
enum class ProxyCommandType : uint8_t {
    UNKNOWN = 0,    // unknown proxy command
    PAUSE = 1,      // text that the manual names for a pause, libzmq 4.3.5 resumes on it
    RESUME = 2,     // text that the manual names for a resume, libzmq 4.3.5 pauses on it
    TERMINATE = 3,  // end the proxy
    STATISTICS = 4, // ask for the eight frame and byte counters
};

/*
 * Proxy command type to string, the text that the control socket sends.
 */
std::string_view fromProxyCommandType(ProxyCommandType proxyCommandType);

/*
 * String to proxy command type.
 */
ProxyCommandType toProxyCommandType(std::string_view proxyCommandType);

/*
 * Sockets of a proxy, every one of them binds in the thread of the proxy.
 */
struct ProxyConfiguration
{
    Definitions::SocketType frontendSocketType
        = Definitions::SocketType::XSUB; // socket of the clients or publishers
    std::string frontendEndpoint;        // endpoint of the frontend socket
    Definitions::SocketType backendSocketType
        = Definitions::SocketType::XPUB; // socket of the servers or subscribers
    std::string backendEndpoint;         // endpoint of the backend socket
    std::string captureEndpoint;         // PUB that copies every message, empty for none
};

/*
 * Counters of a proxy, the eight frames of the STATISTICS reply in their order.
 */
struct ProxyStatistics
{
    uint64_t frontendReceivedMessageCount = 0; // frames received by the frontend
    uint64_t frontendReceivedByteCount = 0;    // bytes received by the frontend
    uint64_t frontendSentMessageCount = 0;     // frames sent by the frontend
    uint64_t frontendSentByteCount = 0;        // bytes sent by the frontend
    uint64_t backendReceivedMessageCount = 0;  // frames received by the backend
    uint64_t backendReceivedByteCount = 0;     // bytes received by the backend
    uint64_t backendSentMessageCount = 0;      // frames sent by the backend
    uint64_t backendSentByteCount = 0;         // bytes sent by the backend
};

/*
 * Read the eight frames of a STATISTICS reply into the counters.
 * Get false when the reply does not hold eight frames of eight bytes.
 */
[[nodiscard]] bool readProxyStatistics(const std::vector<zmq::message_t> &frames,
                                       ProxyStatistics &proxyStatistics);

class Proxy final : public GenericWorker::GenericWorker
{
public:
    /*
     * zmq_proxy_steerable between a frontend and a backend socket in a thread of its own.
     * The owner steers it with pause, resume, getStatistics and stop from one thread, best the one that called start.
     * The control socket of the owner opens with the first command, in the thread that sends it.
     * A command of a thread that does not own the control socket is refused.
     */
    explicit Proxy(Context::Context &context,
                   const Clock::Clock &clock,
                   std::string_view name,
                   const ProxyConfiguration &proxyConfiguration);
    ~Proxy() final;

    // delete copy constructor and copy assignment operator
    Proxy(const Proxy &) = delete;
    Proxy &operator=(const Proxy &) = delete;

    // delete move constructor and move assignment operator
    Proxy(Proxy &&) = delete;
    Proxy &operator=(Proxy &&) = delete;

public:
    /*
     * Stop forwarding until resume, the messages wait in the queues of the sockets.
     * NOTE: libzmq 4.3.5 swaps the effect of PAUSE and RESUME, so pause sends the command that pauses.
     * NOTE: a paused proxy of libzmq 4.3.5 polls without rest while a message waits, keep a pause short.
     */
    [[nodiscard]] bool pause();

    /*
     * Forward again after a pause.
     */
    [[nodiscard]] bool resume();

    /*
     * Ask the proxy for its eight counters.
     */
    [[nodiscard]] bool getStatistics(ProxyStatistics &proxyStatistics);

    /*
     * Send TERMINATE through the control socket and join the thread.
     * A proxy that does not answer TERMINATE in time keeps running and stop returns without the join.
     * It still ends when it reads that TERMINATE, and the destructor waits for that end.
     */
    void stop() final;

public:
    /*
     * Get whether the proxy is paused.
     */
    [[nodiscard]] bool getPaused() const;

    /*
     * Get the bound endpoint of the frontend with the port of the system, empty before the start.
     */
    [[nodiscard]] std::string getFrontendEndpoint() const;

    /*
     * Get the bound endpoint of the backend with the port of the system, empty before the start.
     */
    [[nodiscard]] std::string getBackendEndpoint() const;

    /*
     * Get the bound endpoint of the capture with the port of the system, empty before the start and without a capture.
     */
    [[nodiscard]] std::string getCaptureEndpoint() const;

protected:
    /*
     * Open and bind the frontend, backend, capture and control sockets in the thread of the proxy.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the sockets of the proxy in its thread.
     */
    void closeSockets() final;

    /*
     * Run zmq_proxy_steerable until TERMINATE or the termination of the context.
     */
    void runLoop(Reactor::Reactor &reactor) final;

    /*
     * Ignore messages, the proxy runs no reactor.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Ignore the timers, the proxy runs no reactor.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Send a command through the control socket and receive the reply of the proxy into the frames.
     */
    [[nodiscard]] bool sendProxyCommand(ProxyCommandType proxyCommandType,
                                        std::vector<zmq::message_t> &frames);

private:
    const ProxyConfiguration proxyConfiguration; // sockets of the proxy
    const std::string controlEndpoint;           // inproc endpoint of the control socket
    Socket::Socket frontendSocket;               // frontend socket in the thread of the proxy
    Socket::Socket backendSocket;                // backend socket in the thread of the proxy
    Socket::Socket captureSocket;                // capture socket in the thread of the proxy
    Socket::Socket controlSocket;                // REP control socket in the thread of the proxy
    Socket::Socket commandSocket;                // REQ control socket in the thread of the owner
    mutable std::mutex endpointMutex;            // lock of the bound endpoints
    std::string frontendEndpoint;                // bound endpoint of the frontend
    std::string backendEndpoint;                 // bound endpoint of the backend
    std::string captureEndpoint;                 // bound endpoint of the capture, empty without one
    std::atomic<bool> paused;                    // proxy is paused
};

} // namespace netcom::Proxy

#endif // NETCOM_PROXY_H
