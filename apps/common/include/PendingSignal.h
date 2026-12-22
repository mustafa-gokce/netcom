#ifndef NETCOM_PENDING_SIGNAL_H
#define NETCOM_PENDING_SIGNAL_H

#include <zmq.h>

namespace netcom::PendingSignal {

class PendingSignal final
{
public:
    /*
     * SIGUSR1 that is blocked and pending, a class of the draft API build with a source file per platform.
     * Its wait is zmq_ppoll with an empty mask, which unblocks the signal, so the handler runs and the wait ends with EINTR.
     * One object at a time, the handler and the saved mask live in the source file of the platform.
     */
    PendingSignal();
    ~PendingSignal();

    // delete copy constructor and copy assignment operator
    PendingSignal(const PendingSignal &) = delete;
    PendingSignal &operator=(const PendingSignal &) = delete;

    // delete move constructor and move assignment operator
    PendingSignal(PendingSignal &&) = delete;
    PendingSignal &operator=(PendingSignal &&) = delete;

public:
    /*
     * Install the handler of SIGUSR1, block the signal and raise it, so it waits until a mask unblocks it.
     * Get false on Windows, which has no SIGUSR1 and no signal mask.
     */
    [[nodiscard]] bool open();

    /*
     * Wait for the items with zmq_ppoll and the empty mask, get its result: -1 with EINTR once the handler ran.
     * Without an open signal the wait has no mask, on Windows zmq_ppoll then gives -1 with ENOTSUP.
     */
    [[nodiscard]] int wait(zmq_pollitem_t *items, int itemCount, int timeoutMilliseconds) const;

    /*
     * Give the thread its mask and the signal its handler back, a signal that is still pending runs the handler first.
     */
    void close();

public:
    /*
     * Get whether the handler ran since the last open().
     */
    [[nodiscard]] bool getDelivered() const;

private:
    bool opened; // signal is blocked and pending or was delivered since open()
};

} // namespace netcom::PendingSignal

#endif // NETCOM_PENDING_SIGNAL_H
