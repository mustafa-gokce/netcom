#ifndef NETCOM_THREAD_PIPE_H
#define NETCOM_THREAD_PIPE_H

#include <string>
#include <string_view>

#include "../../core/include/Definitions.h"
#include "../include/Context.h"
#include "../include/Socket.h"

namespace netcom::ThreadPipe {

class ThreadPipe final
{
public:
    /*
     * One end of an inproc PAIR between two threads that carries thread commands.
     * Each end is a ThreadPipe of its own, opened in the thread that uses it.
     * One end binds and the other connects, the log lines name them bound pipe and connected pipe.
     * Connecting before binding works on inproc since libzmq 4.0.0, the ends open in any order.
     */
    explicit ThreadPipe(Context::Context &context, std::string_view endpoint, bool bound);
    ~ThreadPipe();

    // delete copy constructor and copy assignment operator
    ThreadPipe(const ThreadPipe &) = delete;
    ThreadPipe &operator=(const ThreadPipe &) = delete;

    // delete move constructor and move assignment operator
    ThreadPipe(ThreadPipe &&) = delete;
    ThreadPipe &operator=(ThreadPipe &&) = delete;

public:
    /*
     * Open the end in the calling thread and bind or connect it.
     * A bound end gets BOUND and a connected one CONNECTED.
     * An endpoint that another pipe holds gets BIND_FAILED.
     * The pipe does not linger on close, a command that nobody read is dropped.
     */
    [[nodiscard]] Definitions::SocketStatusType open();

    /*
     * Send a command of one frame to the other end, without waiting.
     * A full queue or a bound end without a peer gives WOULD_BLOCK, a connected end may send before the bind.
     * The command UNKNOWN is never sent and gets SEND_FAILED.
     */
    [[nodiscard]] Definitions::SocketStatusType sendCommand(
        Definitions::ThreadCommandType threadCommandType);

    /*
     * Receive the next command from the other end, a frame that holds no known command is UNKNOWN.
     */
    [[nodiscard]] Definitions::SocketStatusType receiveCommand(
        Definitions::ThreadCommandType &threadCommandType, bool nonBlocking);

    /*
     * Close the end in the thread that opened it.
     * A bound end unbinds first, so that its endpoint is free for the next open at once.
     */
    void close();

public:
    /*
     * Get the socket of the end, so that a reactor can watch it.
     */
    [[nodiscard]] Socket::Socket &getSocket();

    /*
     * Get the inproc endpoint of the pipe.
     */
    [[nodiscard]] std::string getEndpoint() const;

    /*
     * Get whether the end binds.
     */
    [[nodiscard]] bool getBound() const;

private:
    Context::Context &context;  // reference for context
    const std::string endpoint; // inproc endpoint of the pipe
    const bool bound;           // end binds, the other end connects
    Socket::Socket socket;      // PAIR socket of the end
};

} // namespace netcom::ThreadPipe

#endif // NETCOM_THREAD_PIPE_H
