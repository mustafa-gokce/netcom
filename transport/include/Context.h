#ifndef NETCOM_CONTEXT_H
#define NETCOM_CONTEXT_H

#include <atomic>

#include <zmq.hpp>

namespace netcom::Context {

class Context final
{
public:
    /*
     * Context of the sockets of a process, the one object that every thread gets by reference.
     * It applies the I/O thread count and the maximum socket count of Settings or of the arguments.
     * A count that libzmq refuses keeps its default and leaves getConfigured false.
     * The context stays usable then, and the other count is applied all the same.
     * Its destruction terminates the context, which waits until every socket of it is closed.
     */
    Context();
    explicit Context(int ioThreadCount, int maximumSocketCount);
    ~Context();

    // delete copy constructor and copy assignment operator
    Context(const Context &) = delete;
    Context &operator=(const Context &) = delete;

    // delete move constructor and move assignment operator
    Context(Context &&) = delete;
    Context &operator=(Context &&) = delete;

public:
    /*
     * Shut the context down, so that every blocking call on its sockets returns with ETERM.
     * Shutting down twice does nothing, any thread may call it.
     * The sockets must still be closed before the context is destroyed.
     */
    void shutdown();

public:
    /*
     * Get whether every option of the context was applied.
     */
    [[nodiscard]] bool getConfigured() const;

    /*
     * Get whether the context was shut down.
     */
    [[nodiscard]] bool getShutDown() const;

    /*
     * Get the I/O thread count that the context was asked for.
     */
    [[nodiscard]] int getIoThreadCount() const;

    /*
     * Get the maximum socket count that the context was asked for.
     */
    [[nodiscard]] int getMaximumSocketCount() const;

    /*
     * Get the cppzmq context that the sockets of the transport library are created in.
     */
    [[nodiscard]] zmq::context_t &getContext();

private:
    const int ioThreadCount;      // I/O threads of the context
    const int maximumSocketCount; // most sockets of the context
    zmq::context_t context;       // context of the sockets
    bool configured;              // every option of the context was applied
    std::atomic<bool> shutDown;   // context was shut down
};

} // namespace netcom::Context

#endif // NETCOM_CONTEXT_H
