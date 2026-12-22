#include "../include/Proxy.h"

#include <cstring>
#include <string>

#include <zmq.h>

#include "../../core/include/Endpoint.h"
#include "../../core/include/Settings.h"
#include "../../core/include/Utils.h"
#include "../include/Poller.h"

namespace netcom::Proxy {

namespace {

/*
 * Receive every frame of a reply of the proxy through the libzmq handle.
 * The statistics hold eight frames, more than the socket class keeps in a build with a small frame count.
 */
[[nodiscard]] bool receiveReply(void *handle, std::vector<zmq::message_t> &frames)
{
    // receive the frames up to the last one
    frames.clear();
    int moreFrames = 1;
    while (moreFrames != 0) {
        // frame must be received without waiting
        frames.emplace_back();
        if (zmq_msg_recv(frames.back().handle(), handle, ZMQ_DONTWAIT) == -1) {
            frames.clear();
            return false;
        }

        // socket must tell whether another frame follows
        size_t moreSize = sizeof(moreFrames);
        if (zmq_getsockopt(handle, ZMQ_RCVMORE, &moreFrames, &moreSize) == -1) {
            frames.clear();
            return false;
        }
    }

    // reply received successfully
    return true;
}

/*
 * Unbind an in-process endpoint of an open socket before its close.
 * NOTE: libzmq frees an in-process endpoint only a moment after the close of its socket.
 * A context that is shut down frees every endpoint itself.
 */
void unbindInprocEndpoint(Socket::Socket &socket, const bool contextShutDown)
{
    // socket must be open in a context that runs
    if (!socket.getOpened() || contextShutDown) {
        return;
    }

    // endpoint must be an in-process one
    const std::string endpoint = socket.getLastEndpoint();
    if (!Endpoint::isInprocEndpoint(endpoint)) {
        return;
    }

    // free the endpoint
    [[maybe_unused]] const Definitions::SocketStatusType unbindStatusType = socket.unbind(endpoint);
}

} // namespace

std::string_view fromProxyCommandType(const ProxyCommandType proxyCommandType)
{
    switch (proxyCommandType) {
    case ProxyCommandType::PAUSE: {
        return {"PAUSE"};
    }
    case ProxyCommandType::RESUME: {
        return {"RESUME"};
    }
    case ProxyCommandType::TERMINATE: {
        return {"TERMINATE"};
    }
    case ProxyCommandType::STATISTICS: {
        return {"STATISTICS"};
    }
    case ProxyCommandType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

ProxyCommandType toProxyCommandType(const std::string_view proxyCommandType)
{
    if (proxyCommandType == std::string_view("PAUSE")) {
        return ProxyCommandType::PAUSE;
    }
    if (proxyCommandType == std::string_view("RESUME")) {
        return ProxyCommandType::RESUME;
    }
    if (proxyCommandType == std::string_view("TERMINATE")) {
        return ProxyCommandType::TERMINATE;
    }
    if (proxyCommandType == std::string_view("STATISTICS")) {
        return ProxyCommandType::STATISTICS;
    }
    return ProxyCommandType::UNKNOWN;
}

bool readProxyStatistics(const std::vector<zmq::message_t> &frames, ProxyStatistics &proxyStatistics)
{
    // reply must hold eight frames
    static constexpr size_t statisticsFrameCount = 8;
    if (frames.size() != statisticsFrameCount) {
        return false;
    }

    // read the number of every frame
    std::vector<uint64_t> numbers(statisticsFrameCount, 0);
    for (size_t index = 0; index < statisticsFrameCount; ++index) {
        // frame must hold eight bytes
        if (frames.at(index).size() != sizeof(uint64_t)) {
            return false;
        }

        // copy the number in the byte order of the machine
        std::memcpy(&numbers.at(index), frames.at(index).data(), sizeof(uint64_t));
    }

    // keep the numbers in the order of the reply
    proxyStatistics.frontendReceivedMessageCount = numbers.at(0);
    proxyStatistics.frontendReceivedByteCount = numbers.at(1);
    proxyStatistics.frontendSentMessageCount = numbers.at(2);
    proxyStatistics.frontendSentByteCount = numbers.at(3);
    proxyStatistics.backendReceivedMessageCount = numbers.at(4);
    proxyStatistics.backendReceivedByteCount = numbers.at(5);
    proxyStatistics.backendSentMessageCount = numbers.at(6);
    proxyStatistics.backendSentByteCount = numbers.at(7);

    // statistics read successfully
    return true;
}

Proxy::Proxy(Context::Context &context,
             const Clock::Clock &clock,
             const std::string_view name,
             const ProxyConfiguration &proxyConfiguration)
    : GenericWorker::GenericWorker(context, clock, name)
    , proxyConfiguration(proxyConfiguration)
    , controlEndpoint(Endpoint::getInprocEndpoint(std::string(name) + ".control"))
    , frontendSocket(context, proxyConfiguration.frontendSocketType, std::string(name) + ".frontend")
    , backendSocket(context, proxyConfiguration.backendSocketType, std::string(name) + ".backend")
    , captureSocket(context, Definitions::SocketType::PUB, std::string(name) + ".capture")
    , controlSocket(context, Definitions::SocketType::REP, std::string(name) + ".control")
    , commandSocket(context, Definitions::SocketType::REQ, std::string(name) + ".command")
    , endpointMutex()
    , frontendEndpoint()
    , backendEndpoint()
    , captureEndpoint()
    , paused(false)
{}

Proxy::~Proxy()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();

    // join a proxy that did not end on its TERMINATE
    GenericWorker::GenericWorker::stop();
}

bool Proxy::pause()
{
    /*
     * Send the command that pauses the proxy.
     * NOTE: libzmq 4.3.5 swaps the commands and its RESUME pauses, the tests of both states catch a fix.
     */
    std::vector<zmq::message_t> frames;
    if (!this->sendProxyCommand(ProxyCommandType::RESUME, frames)) {
        return false;
    }

    // keep track of the pause
    this->paused = true;

    // proxy paused successfully
    return true;
}

bool Proxy::resume()
{
    /*
     * Send the command that resumes the proxy.
     * NOTE: libzmq 4.3.5 swaps the commands and its PAUSE resumes, the tests of both states catch a fix.
     */
    std::vector<zmq::message_t> frames;
    if (!this->sendProxyCommand(ProxyCommandType::PAUSE, frames)) {
        return false;
    }

    // keep track of the resume
    this->paused = false;

    // proxy resumed successfully
    return true;
}

bool Proxy::getStatistics(ProxyStatistics &proxyStatistics)
{
    // proxy must answer the command
    std::vector<zmq::message_t> frames;
    if (!this->sendProxyCommand(ProxyCommandType::STATISTICS, frames)) {
        return false;
    }

    // read the counters of the reply
    return readProxyStatistics(frames, proxyStatistics);
}

void Proxy::stop()
{
    // running proxy must end on TERMINATE before the join
    if (this->getRunning()) {
        std::vector<zmq::message_t> frames;
        const bool terminated = this->sendProxyCommand(ProxyCommandType::TERMINATE, frames);
        if (!terminated && this->getRunning()) {
            // warn the user
            const std::string warningMessage = "Proxy " + this->getName()
                                               + " still runs without its TERMINATE";
            Utils::logWarning(warningMessage);

            // do not proceed further
            return;
        }
    }

    // close the control socket of the owner
    this->commandSocket.close();

    // join the thread and free the thread pipe
    GenericWorker::GenericWorker::stop();

    // forget the pause of a proxy that ended
    if (!this->getRunning()) {
        this->paused = false;
    }
}

bool Proxy::getPaused() const
{
    // expose whether the proxy is paused
    return this->paused;
}

std::string Proxy::getFrontendEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->endpointMutex);
    return this->frontendEndpoint;
}

std::string Proxy::getBackendEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->endpointMutex);
    return this->backendEndpoint;
}

std::string Proxy::getCaptureEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->endpointMutex);
    return this->captureEndpoint;
}

bool Proxy::openSockets([[maybe_unused]] Reactor::Reactor &reactor)
{
    // frontend and backend must open and bind
    if (this->frontendSocket.open() != Definitions::SocketStatusType::OPENED
        || this->frontendSocket.bind(this->proxyConfiguration.frontendEndpoint)
               != Definitions::SocketStatusType::BOUND
        || this->backendSocket.open() != Definitions::SocketStatusType::OPENED
        || this->backendSocket.bind(this->proxyConfiguration.backendEndpoint)
               != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // capture must open and bind when it is configured
    if (!this->proxyConfiguration.captureEndpoint.empty()
        && (this->captureSocket.open() != Definitions::SocketStatusType::OPENED
            || this->captureSocket.bind(this->proxyConfiguration.captureEndpoint)
                   != Definitions::SocketStatusType::BOUND)) {
        return false;
    }

    // control must open and bind
    if (this->controlSocket.open() != Definitions::SocketStatusType::OPENED
        || this->controlSocket.bind(this->controlEndpoint) != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // keep the endpoints with the ports of the system
    {
        const std::lock_guard<std::mutex> locker(this->endpointMutex);
        this->frontendEndpoint = this->frontendSocket.getLastEndpoint();
        this->backendEndpoint = this->backendSocket.getLastEndpoint();
        this->captureEndpoint = this->proxyConfiguration.captureEndpoint.empty()
                                    ? std::string()
                                    : this->captureSocket.getLastEndpoint();
    }

    // sockets opened successfully
    return true;
}

void Proxy::closeSockets()
{
    // unbind the in-process endpoints before the close
    const bool contextShutDown = this->getContext().getShutDown();
    unbindInprocEndpoint(this->controlSocket, contextShutDown);
    unbindInprocEndpoint(this->frontendSocket, contextShutDown);
    unbindInprocEndpoint(this->backendSocket, contextShutDown);
    unbindInprocEndpoint(this->captureSocket, contextShutDown);

    // close the sockets in the thread that owns them
    this->controlSocket.close();
    this->captureSocket.close();
    this->backendSocket.close();
    this->frontendSocket.close();

    // forget the endpoints under the lock
    const std::lock_guard<std::mutex> locker(this->endpointMutex);
    this->frontendEndpoint.clear();
    this->backendEndpoint.clear();
    this->captureEndpoint.clear();
}

void Proxy::runLoop([[maybe_unused]] Reactor::Reactor &reactor)
{
    // frontend, backend and control must have their handles
    void *frontendHandle = this->frontendSocket.getHandle();
    void *backendHandle = this->backendSocket.getHandle();
    void *controlHandle = this->controlSocket.getHandle();
    if (frontendHandle == nullptr || backendHandle == nullptr || controlHandle == nullptr) {
        return;
    }

    // forward with the optional capture until TERMINATE
    void *captureHandle = this->captureSocket.getHandle();
    if (zmq_proxy_steerable(frontendHandle, backendHandle, captureHandle, controlHandle) != -1) {
        return;
    }

    // error must not be the shutdown of the context
    const int errorNumber = zmq_errno();
    if (errorNumber == ETERM) {
        return;
    }

    // warn the user
    const std::string warningMessage = "Proxy " + this->getName() + " ended with the error "
                                       + std::to_string(errorNumber) + " "
                                       + zmq_strerror(errorNumber);
    Utils::logWarning(warningMessage);
}

void Proxy::onReceivedMessage([[maybe_unused]] const size_t socketIndex,
                              [[maybe_unused]] std::vector<zmq::message_t> &frames)
{
    // the proxy runs no reactor
}

void Proxy::maintain([[maybe_unused]] const std::chrono::milliseconds currentTime)
{
    // the proxy runs no reactor
}

bool Proxy::sendProxyCommand(const ProxyCommandType proxyCommandType,
                             std::vector<zmq::message_t> &frames)
{
    // command must be known
    if (proxyCommandType == ProxyCommandType::UNKNOWN) {
        return false;
    }

    // proxy must run
    if (!this->getRunning()) {
        // warn the user
        const std::string warningMessage = "Proxy " + this->getName() + " does not run";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // control socket of the owner must open with the first command and never linger
    if (!this->commandSocket.getOpened()) {
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        if (this->commandSocket.open(socketOptions) != Definitions::SocketStatusType::OPENED
            || this->commandSocket.connect(this->controlEndpoint)
                   != Definitions::SocketStatusType::CONNECTED) {
            this->commandSocket.close();
            return false;
        }
    }

    // command must be sent as one frame
    const std::string_view commandText = fromProxyCommandType(proxyCommandType);
    frames.clear();
    frames.emplace_back(commandText.data(), commandText.size());
    const Definitions::SocketStatusType sendStatusType = this->commandSocket.send(frames, true);
    if (sendStatusType != Definitions::SocketStatusType::SENT) {
        // let the next command of this thread open a new socket
        if (sendStatusType != Definitions::SocketStatusType::WRONG_THREAD) {
            this->commandSocket.close();
        }
        return false;
    }

    // wait for the reply in poll periods up to the request timeout
    Poller::Poller poller;
    const size_t commandIndex = poller.add(this->commandSocket, Poller::PollEventType::READABLE);
    const size_t sliceCount = static_cast<size_t>(Settings::REQUEST_TIMEOUT_MSEC
                                                  / Settings::POLL_PERIOD_MSEC);
    bool replied = false;
    for (size_t slice = 0; slice < sliceCount && !replied; ++slice) {
        // poll must not fail in a context that runs
        const Poller::PollStatusType pollStatusType = poller.poll(Settings::POLL_PERIOD_MSEC);
        if (pollStatusType == Poller::PollStatusType::TERMINATED
            || pollStatusType == Poller::PollStatusType::FAILED) {
            break;
        }
        replied = poller.getReadable(commandIndex);

        // proxy must still run while the reply is missing
        if (!replied && !this->getRunning()) {
            break;
        }
    }

    // reply must arrive whole
    if (!replied || !receiveReply(this->commandSocket.getHandle(), frames)) {
        // warn the user
        const std::string warningMessage = "Proxy " + this->getName() + " did not answer "
                                           + std::string(commandText);
        Utils::logWarning(warningMessage);

        // do not proceed further with a socket that waits for a lost reply
        this->commandSocket.close();
        return false;
    }

    // command answered successfully
    return true;
}

} // namespace netcom::Proxy
