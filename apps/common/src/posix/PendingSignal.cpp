#include "../../include/PendingSignal.h"

#include <cerrno>
#include <string>
#include <system_error>

#include <pthread.h>
#include <signal.h>

#include "../../../../core/include/Utils.h"

namespace netcom::PendingSignal {

namespace {

volatile sig_atomic_t deliveredCount = 0; // deliveries of SIGUSR1 since the last open()
sigset_t previousMask;                    // mask of the thread before open()
sigset_t waitMask;                        // empty mask for the wait
struct sigaction previousAction;          // handler of SIGUSR1 before open()

/*
 * Count a delivery of SIGUSR1, the only work that a handler may do here.
 */
void countDelivery([[maybe_unused]] const int signalNumber)
{
    // count the delivery
    deliveredCount = deliveredCount + 1;
}

} // namespace

PendingSignal::PendingSignal()
    : opened(false)
{}

PendingSignal::~PendingSignal()
{
    // give the mask and the handler back
    this->close();
}

bool PendingSignal::open()
{
    // one open at a time
    if (this->opened) {
        return true;
    }

    // the handler counts, the blocked signal stays pending until a mask unblocks it
    deliveredCount = 0;
    struct sigaction action = {};
    action.sa_handler = countDelivery;
    sigemptyset(&action.sa_mask);
    sigset_t blockedMask;
    sigemptyset(&blockedMask);
    sigaddset(&blockedMask, SIGUSR1);
    sigemptyset(&waitMask);
    if (sigaction(SIGUSR1, &action, &previousAction) != 0) {
        Utils::logWarning("Pending signal can not install its handler: "
                          + std::generic_category().message(errno));
        return false;
    }
    const int maskResult = pthread_sigmask(SIG_BLOCK, &blockedMask, &previousMask);
    if (maskResult != 0) {
        Utils::logWarning("Pending signal can not block SIGUSR1: "
                          + std::generic_category().message(maskResult));
        sigaction(SIGUSR1, &previousAction, nullptr);
        return false;
    }
    this->opened = true;
    raise(SIGUSR1);
    return true;
}

void PendingSignal::close()
{
    // a signal that is still pending is delivered when the old mask unblocks it
    if (!this->opened) {
        return;
    }
    pthread_sigmask(SIG_SETMASK, &previousMask, nullptr);
    sigaction(SIGUSR1, &previousAction, nullptr);
    this->opened = false;
}

int PendingSignal::wait(zmq_pollitem_t *items,
                        const int itemCount,
                        const int timeoutMilliseconds) const
{
    // the empty mask unblocks the pending signal for the time of the wait
    return zmq_ppoll(items, itemCount, timeoutMilliseconds, this->opened ? &waitMask : nullptr);
}

bool PendingSignal::getDelivered() const
{
    // the handler counted at least one delivery since this signal was opened
    return this->opened && deliveredCount > 0;
}

} // namespace netcom::PendingSignal
