#ifndef NETCOM_SOCKET_H
#define NETCOM_SOCKET_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <zmq.hpp>

#include "../../core/include/Definitions.h"
#include "../include/Context.h"
#include "../include/SocketOptions.h"

namespace netcom::Socket {

/*
 * Get a property of the connection that delivered a received frame, such as the User-Id of ZAP.
 * Get an empty text when the connection has no such property.
 */
[[nodiscard]] std::string getMessageProperty(const zmq::message_t &frame, std::string_view property);

class Socket final
{
public:
    /*
     * Socket of one thread and the only place where netcom catches zmq::error_t.
     * The socket is created in open() in the thread that becomes its owner.
     * Every call from another thread that uses the ZeroMQ socket is refused, with WRONG_THREAD where it has a status.
     * Every failure is a status and logs a warning that names the socket, nothing throws past it.
     * NOT_OPENED, WOULD_BLOCK and the TERMINATED of a send or a receive, the ordered stop of the context, log none.
     */
    explicit Socket(Context::Context &context,
                    Definitions::SocketType socketType,
                    std::string_view name);
    ~Socket();

    // delete copy constructor and copy assignment operator
    Socket(const Socket &) = delete;
    Socket &operator=(const Socket &) = delete;

    // delete move constructor and move assignment operator
    Socket(Socket &&) = delete;
    Socket &operator=(Socket &&) = delete;

public:
    /*
     * Create the socket in the calling thread, which becomes its owner, and apply the options.
     * Close an open socket first, so a client can reopen its socket after repeated timeouts.
     * An open socket of another thread gives WRONG_THREAD, any thread may open a closed one.
     * A socket that can not be created, as above the maximum socket count, is OPTION_FAILED.
     * An option that the type or the mechanism of the socket does not know is OPTION_FAILED too.
     */
    [[nodiscard]] Definitions::SocketStatusType open(
        const SocketOptions::SocketOptions &socketOptions = SocketOptions::SocketOptions());

    /*
     * Bind the socket to an endpoint, the system picks the port of a TCP wildcard endpoint.
     */
    [[nodiscard]] Definitions::SocketStatusType bind(const std::string &endpoint);

    /*
     * Connect the socket to an endpoint, libzmq makes and retries the connection in the background.
     */
    [[nodiscard]] Definitions::SocketStatusType connect(const std::string &endpoint);

    /*
     * Unbind the socket from an endpoint that it was bound to.
     * OPENED means that the socket stays open, an unbound inproc endpoint is free at once.
     */
    [[nodiscard]] Definitions::SocketStatusType unbind(const std::string &endpoint);

    /*
     * Disconnect the socket from an endpoint that it was connected to.
     * OPENED means that the socket stays open without the endpoint.
     */
    [[nodiscard]] Definitions::SocketStatusType disconnect(const std::string &endpoint);

    /*
     * Subscribe a SUB socket to the messages whose first frame starts with the prefix bytes.
     * OPENED means that the socket took the subscription.
     * An empty prefix subscribes to every message, a manual XPUB applies a subscription with it.
     */
    [[nodiscard]] Definitions::SocketStatusType subscribe(std::string_view prefix);

    /*
     * Unsubscribe a SUB socket or a manual XPUB from a prefix.
     */
    [[nodiscard]] Definitions::SocketStatusType unsubscribe(std::string_view prefix);

    /*
     * Send the frames as one multipart message, all of them or none.
     * A message without a frame is refused with SEND_FAILED.
     * More frames than the maximum frame count of Settings are refused with TOO_MANY_FRAMES.
     * A non-blocking send gets WOULD_BLOCK where a blocking one would wait, the frames stay intact.
     * A shut down context gives TERMINATED, a router with the mandatory option gives UNROUTABLE.
     * A request or reply socket out of its lock step gives WRONG_STATE.
     * A signal in a blocking send gives SEND_FAILED, a peer that leaves inside a message may give it or SENT.
     * The frames of a sent message are empty after the call.
     * A RADIO or DGRAM body above Settings::MAXIMUM_DATAGRAM_PAYLOAD_SIZE gives SEND_FAILED before libzmq sees it.
     */
    [[nodiscard]] Definitions::SocketStatusType send(std::vector<zmq::message_t> &frames,
                                                     bool nonBlocking);

    /*
     * Receive every frame of the next message into the frames, which are cleared first.
     * A message above the maximum frame count of Settings is dropped whole with TOO_MANY_FRAMES.
     * A non-blocking receive returns WOULD_BLOCK when no message is waiting.
     * A shut down context gives TERMINATED.
     * A signal that interrupts a blocking receive gives RECEIVE_FAILED.
     */
    [[nodiscard]] Definitions::SocketStatusType receive(std::vector<zmq::message_t> &frames,
                                                        bool nonBlocking);

    /*
     * Close the socket, its linger timeout decides what happens to unsent messages.
     * Closing a closed socket does nothing, the destructor closes an open socket in any thread.
     */
    void close();

public:
    /*
     * Get whether the socket is open.
     */
    [[nodiscard]] bool getOpened() const;

    /*
     * Get the type of the socket.
     */
    [[nodiscard]] Definitions::SocketType getSocketType() const;

    /*
     * Get the name of the socket that its log lines carry.
     */
    [[nodiscard]] std::string getName() const;

    /*
     * Get the endpoint that the socket was last bound or connected to, with the port of the system.
     * Get an empty text when the socket is closed, has no endpoint or belongs to another thread.
     */
    [[nodiscard]] std::string getLastEndpoint() const;

    /*
     * Get the libzmq handle for the C API calls of Poller, Monitor and Proxy.
     * Get null when the socket is not open or the calling thread does not own it.
     */
    void *getHandle() const;

    /*
     * Get the number of messages that the socket received.
     */
    [[nodiscard]] uint64_t getIncomingMessageCounter() const;

    /*
     * Get the number of messages that the socket sent.
     */
    [[nodiscard]] uint64_t getOutgoingMessageCounter() const;

private:
    /*
     * Get whether the calling thread owns the socket, warn the user when it does not.
     */
    [[nodiscard]] bool getCalledInOwnerThread() const;

    /*
     * Apply the generic options to the created socket.
     */
    [[nodiscard]] Definitions::SocketStatusType applyOptions(
        const SocketOptions::SocketOptions &socketOptions);

    /*
     * Apply the options of the security mechanism to the created socket.
     * The keys and the password are never logged.
     */
    [[nodiscard]] Definitions::SocketStatusType applySecurityOptions(
        const SocketOptions::SocketOptions &socketOptions);

    /*
     * Close the socket in the calling thread without the owner check, the destructor uses it too.
     */
    void cleanUp();

private:
    Context::Context &context;                    // reference for context
    const Definitions::SocketType socketType;     // type of the socket
    const std::string name;                       // name of the socket in the log lines
    std::unique_ptr<zmq::socket_t> socket;        // socket, recreated by open
    std::thread::id ownerThreadId;                // thread that opened the socket
    std::atomic<bool> opened;                     // socket is open, readable from every thread
    std::atomic<uint64_t> incomingMessageCounter; // received messages, readable from every thread
    std::atomic<uint64_t> outgoingMessageCounter; // sent messages, readable from every thread
};

} // namespace netcom::Socket

#endif // NETCOM_SOCKET_H
