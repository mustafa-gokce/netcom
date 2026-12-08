#include "../include/Context.h"

#include <string>
#include <string_view>

#include <zmq.h>

#include "../../core/include/Settings.h"
#include "../../core/include/Utils.h"

namespace netcom::Context {

namespace {

/*
 * Set an option of a libzmq context, warn the user when libzmq refuses the value.
 * Get false when the context keeps its old value.
 */
[[nodiscard]] bool setContextOption(void *contextHandle,
                                    const int option,
                                    const int value,
                                    const std::string_view optionName)
{
    // context must take the value
    if (zmq_ctx_set(contextHandle, option, value) == -1) {
        // warn the user
        const std::string warningMessage = "Context can not set the " + std::string(optionName)
                                           + " " + std::to_string(value) + " ("
                                           + std::string(zmq_strerror(zmq_errno())) + ")";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // option set successfully
    return true;
}

} // namespace

Context::Context()
    : Context(Settings::IO_THREAD_COUNT, Settings::MAXIMUM_SOCKET_COUNT)
{}

Context::Context(const int ioThreadCount, const int maximumSocketCount)
    : ioThreadCount(ioThreadCount)
    , maximumSocketCount(maximumSocketCount)
    , context()
    , configured(false)
    , shutDown(false)
{
    // apply the counts before the first socket starts the I/O threads, a refused one stays default
    const bool ioThreadCountSet = setContextOption(this->context.handle(),
                                                   ZMQ_IO_THREADS,
                                                   this->ioThreadCount,
                                                   "I/O thread count");
    const bool maximumSocketCountSet = setContextOption(this->context.handle(),
                                                        ZMQ_MAX_SOCKETS,
                                                        this->maximumSocketCount,
                                                        "maximum socket count");

    // keep track of the result
    this->configured = ioThreadCountSet && maximumSocketCountSet;
}

Context::~Context() {}

void Context::shutdown()
{
    // context must not be shut down yet
    if (this->shutDown.exchange(true)) {
        return;
    }

    // shut the context down, which fails only for a context that is gone
    if (zmq_ctx_shutdown(this->context.handle()) == -1) {
        // warn the user
        const std::string warningMessage = "Context can not shut down ("
                                           + std::string(zmq_strerror(zmq_errno())) + ")";
        Utils::logWarning(warningMessage);
    }
}

bool Context::getConfigured() const
{
    // expose whether every option was applied
    return this->configured;
}

bool Context::getShutDown() const
{
    // expose whether the context was shut down
    return this->shutDown;
}

int Context::getIoThreadCount() const
{
    // expose the I/O thread count
    return this->ioThreadCount;
}

int Context::getMaximumSocketCount() const
{
    // expose the maximum socket count
    return this->maximumSocketCount;
}

zmq::context_t &Context::getContext()
{
    // expose the context
    return this->context;
}

} // namespace netcom::Context
