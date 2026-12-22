#include "../include/WorkerPool.h"

#include <algorithm>
#include <cstddef>
#include <string>

#include "../../core/include/Endpoint.h"
#include "../../core/include/Settings.h"
#include "../../core/include/Utils.h"
#include "../../message/include/ControlMessages.h"
#include "../../message/include/Envelope.h"

namespace netcom::WorkerPool {

namespace {

/*
 * Get the bytes of a frame.
 */
[[nodiscard]] std::vector<uint8_t> getFrameBytes(const zmq::message_t &frame)
{
    // expose a copy of the bytes
    const uint8_t *data = static_cast<const uint8_t *>(frame.data());
    return std::vector<uint8_t>(data, data + frame.size());
}

/*
 * Get the bytes of an error response envelope, empty when the envelope can not be built.
 */
[[nodiscard]] std::vector<uint8_t> getErrorResponseBytes(
    const Definitions::MessageStatusType messageStatusType,
    const uint64_t requestId,
    const std::chrono::milliseconds wallTime)
{
    // build the error response and its envelope
    const ControlMessages::ErrorResponse errorResponse(messageStatusType, requestId);
    const Envelope::Envelope envelope(Definitions::fromMessageType(
                                          Definitions::MessageType::ERROR_RESPONSE),
                                      requestId,
                                      wallTime,
                                      errorResponse.getBytes());

    // expose the bytes of a valid envelope
    return envelope.getValid() ? envelope.getBytes() : std::vector<uint8_t>();
}

} // namespace

PoolWorker::PoolWorker(Context::Context &context,
                       const Clock::Clock &clock,
                       const std::string_view name,
                       ServerHandler::ServerHandler &serverHandler,
                       const std::string &backendEndpoint,
                       const uint32_t credit)
    : GenericWorker::GenericWorker(context, clock, name)
    , serverHandler(serverHandler)
    , backendEndpoint(backendEndpoint)
    , credit(credit)
    , workerSocket(context, Definitions::SocketType::DEALER, name)
{}

PoolWorker::~PoolWorker()
{
    // the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

bool PoolWorker::openSockets(Reactor::Reactor &reactor)
{
    // the broker knows the worker by the name that it uses as its routing id
    const std::string workerName = this->getName();
    SocketOptions::SocketOptions socketOptions;
    socketOptions.routingId = std::vector<uint8_t>(workerName.cbegin(), workerName.cend());

    // open the socket in the thread of the worker and connect it to the broker
    if (this->workerSocket.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || this->workerSocket.connect(this->backendEndpoint)
               != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // watch the socket for requests
    [[maybe_unused]] const size_t socketIndex = reactor.addSocket(this->workerSocket);

    // tell the broker how many requests the worker takes, the count in 4 bytes of network order
    std::vector<zmq::message_t> frames;
    frames.emplace_back(WORKER_READY_COMMAND.data(), WORKER_READY_COMMAND.size());
    const std::vector<uint8_t> creditBytes = {static_cast<uint8_t>(this->credit >> 24),
                                              static_cast<uint8_t>(this->credit >> 16),
                                              static_cast<uint8_t>(this->credit >> 8),
                                              static_cast<uint8_t>(this->credit)};
    frames.emplace_back(creditBytes.data(), creditBytes.size());
    return this->workerSocket.send(frames, true) == Definitions::SocketStatusType::SENT;
}

void PoolWorker::closeSockets()
{
    // close the socket in the thread that owns it
    this->workerSocket.close();
}

void PoolWorker::onReceivedMessage([[maybe_unused]] const size_t socketIndex,
                                   std::vector<zmq::message_t> &frames)
{
    // request must hold the client routing id, the user id and the envelope
    if (frames.size() != 3) {
        // warn the user
        const std::string warningMessage = "Worker " + this->getName() + " dropped a message of "
                                           + std::to_string(frames.size()) + " frames";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // envelope must decode, the broker passes on only envelopes that decoded
    ServerHandler::PeerRequest peerRequest;
    peerRequest.routingId = getFrameBytes(frames.at(0));
    peerRequest.userId = frames.at(1).to_string();
    const Definitions::MessageStatusType messageStatusType
        = Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(2).data()),
                                 frames.at(2).size(),
                                 peerRequest.envelope);

    // ask the handler, it runs in this thread
    std::vector<uint8_t> response;
    Definitions::MessageStatusType handlerStatusType = messageStatusType;
    if (messageStatusType == Definitions::MessageStatusType::DECODED) {
        handlerStatusType = this->serverHandler.onReceivedRequest(peerRequest, response);
    }

    // a handler of a pool answers at once, the worker has no way to answer later
    if (handlerStatusType == Definitions::MessageStatusType::DECODED && response.empty()) {
        // warn the user
        const std::string warningMessage = "Worker " + this->getName()
                                           + " got an empty response of its handler";
        Utils::logWarning(warningMessage);
        handlerStatusType = Definitions::MessageStatusType::UNKNOWN;
    }

    // a refusal goes back as an error response
    if (handlerStatusType != Definitions::MessageStatusType::DECODED) {
        response = getErrorResponseBytes(handlerStatusType,
                                         peerRequest.envelope.getRequestId(),
                                         this->getClock().getWallTime());
    }

    // send the response with the routing id of the client, it also returns one credit to the broker
    std::vector<zmq::message_t> responseFrames;
    responseFrames.emplace_back(peerRequest.routingId.data(), peerRequest.routingId.size());
    responseFrames.emplace_back(response.data(), response.size());
    const Definitions::SocketStatusType socketStatusType = this->workerSocket.send(responseFrames,
                                                                                   true);
    if (socketStatusType != Definitions::SocketStatusType::SENT) {
        // warn the user
        const std::string warningMessage = "Worker " + this->getName()
                                           + " can not send its response: "
                                           + std::string(
                                               Definitions::fromSocketStatusType(socketStatusType));
        Utils::logWarning(warningMessage);
    }
}

void PoolWorker::maintain([[maybe_unused]] const std::chrono::milliseconds currentTime)
{
    // the worker has no timers
}

WorkerPool::WorkerPool(Context::Context &context,
                       const Clock::Clock &clock,
                       const std::string_view name,
                       netcom::ServerHandler::ServerHandler &serverHandler,
                       const std::string &frontendEndpoint,
                       const size_t workerCount,
                       const WorkerSelector::SelectionStrategyType selectionStrategyType,
                       const uint32_t seed,
                       const SocketOptions::SocketOptions &frontendOptions)
    : GenericWorker::GenericWorker(context, clock, name)
    , serverHandler(serverHandler)
    , frontendEndpoint(frontendEndpoint)
    , frontendOptions(frontendOptions)
    , backendEndpoint(Endpoint::getInprocEndpoint(std::string(name) + ".backend"))
    , workerCount(workerCount)
    , routerServer(context, clock, *this, name)
    , backendSocket(context, Definitions::SocketType::ROUTER, std::string(name) + ".backend")
    , workerSelector(selectionStrategyType, seed)
    , poolWorkers()
    , workerIndexes()
    , workerRoutingIds()
    , queuedRequests()
    , firstWorkerIndex(0)
    , frontendIndex(0)
    , backendIndex(0)
    , counterMutex()
    , boundFrontendEndpoint()
    , answeredCounts(workerCount, 0)
{
    // create the workers, each one is named after the pool and its index
    for (size_t workerIndex = 0; workerIndex < this->workerCount; ++workerIndex) {
        const std::string workerName = std::string(name) + ".worker" + std::to_string(workerIndex);
        this->workerRoutingIds.push_back(
            std::vector<uint8_t>(workerName.cbegin(), workerName.cend()));
        this->workerIndexes.emplace(this->workerRoutingIds.back(), workerIndex);
        this->poolWorkers.emplace_back(new PoolWorker(context,
                                                      clock,
                                                      workerName,
                                                      this->serverHandler,
                                                      this->backendEndpoint,
                                                      Settings::WORKER_CREDIT_COUNT));
    }
}

WorkerPool::~WorkerPool()
{
    // the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

std::string WorkerPool::getFrontendEndpoint() const
{
    // expose the endpoint under the lock, the broker thread sets it
    const std::lock_guard<std::mutex> locker(this->counterMutex);
    return this->boundFrontendEndpoint;
}

std::vector<uint64_t> WorkerPool::getAnsweredCounts() const
{
    // expose a copy under the lock, the broker thread counts
    const std::lock_guard<std::mutex> locker(this->counterMutex);
    return this->answeredCounts;
}

bool WorkerPool::openSockets(Reactor::Reactor &reactor)
{
    // pool must have a worker
    if (this->workerCount == 0) {
        // warn the user
        const std::string warningMessage = "Pool " + this->getName() + " has no worker";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // open the frontend of the clients
    if (this->routerServer.open(this->frontendEndpoint, this->frontendOptions)
        != Definitions::SocketStatusType::BOUND) {
        return false;
    }
    {
        const std::lock_guard<std::mutex> locker(this->counterMutex);
        this->boundFrontendEndpoint = this->routerServer.getEndpoint();
    }

    // open the backend of the workers, a request to a worker that left must fail loudly
    SocketOptions::SocketOptions backendOptions;
    backendOptions.routerMandatory = true;
    if (this->backendSocket.open(backendOptions) != Definitions::SocketStatusType::OPENED
        || this->backendSocket.bind(this->backendEndpoint) != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // watch both sockets
    this->frontendIndex = reactor.addSocket(this->routerServer.getSocket());
    this->backendIndex = reactor.addSocket(this->backendSocket);

    // the selector knows every worker without credit, which each one sends with its READY message
    for (size_t workerIndex = 0; workerIndex < this->workerCount; ++workerIndex) {
        const size_t selectorIndex = this->workerSelector.addWorker();
        if (workerIndex == 0) {
            this->firstWorkerIndex = selectorIndex;
        }
    }

    // start the workers in this thread, so that their thread pipes stay in one thread
    return std::all_of(this->poolWorkers.cbegin(),
                       this->poolWorkers.cend(),
                       [](const std::unique_ptr<PoolWorker> &poolWorker) {
                           return poolWorker->start();
                       });
}

void WorkerPool::closeSockets()
{
    // stop the workers in the thread that started them, a worker that never started does nothing
    std::for_each(this->poolWorkers.cbegin(),
                  this->poolWorkers.cend(),
                  [](const std::unique_ptr<PoolWorker> &poolWorker) { poolWorker->stop(); });

    // forget the workers and the requests, a later start begins again
    if (this->workerSelector.getWorkerCount() == this->workerCount) {
        for (size_t workerIndex = 0; workerIndex < this->workerCount; ++workerIndex) {
            this->workerSelector.removeWorker(this->firstWorkerIndex + workerIndex);
        }
    }
    this->queuedRequests.clear();

    // free the in-process backend endpoint before the socket closes, so a restart can bind it at once
    if (this->backendSocket.getLastEndpoint() == this->backendEndpoint
        && !this->getContext().getShutDown()) {
        [[maybe_unused]] const Definitions::SocketStatusType unbindStatusType
            = this->backendSocket.unbind(this->backendEndpoint);
    }

    // close the sockets in the thread that owns them
    this->backendSocket.close();
    this->routerServer.close();

    // the frontend endpoint is free again
    const std::lock_guard<std::mutex> locker(this->counterMutex);
    this->boundFrontendEndpoint.clear();
}

void WorkerPool::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // a worker sends credit or a response
    if (socketIndex == this->backendIndex) {
        this->onReceivedWorkerMessage(frames);
        return;
    }

    // the router server decodes the request of a client and calls onReceivedRequest
    if (socketIndex == this->frontendIndex) {
        [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
            = this->routerServer.onReceivedMessage(frames);
    }
}

void WorkerPool::maintain(const std::chrono::milliseconds currentTime)
{
    // the router server forgets silent peers
    this->routerServer.maintain(currentTime);
}

Definitions::MessageStatusType WorkerPool::onReceivedRequest(
    const netcom::ServerHandler::PeerRequest &peerRequest,
    [[maybe_unused]] std::vector<uint8_t> &response)
{
    // queue must not be full, the client may try again later
    if (this->queuedRequests.size() >= Settings::MaximumPendingRequests) {
        return Definitions::MessageStatusType::BUSY;
    }

    // queue the request, the request id is the key that STICKY_KEY keeps on one worker
    QueuedRequest queuedRequest;
    queuedRequest.routingId = peerRequest.routingId;
    queuedRequest.envelopeBytes = peerRequest.envelope.getBytes();
    queuedRequest.userId = peerRequest.userId;
    queuedRequest.key = peerRequest.envelope.getRequestId();
    this->queuedRequests.push_back(queuedRequest);

    // pass it on when a worker has credit
    this->dispatchRequests();

    // the response comes later from a worker, with the empty response
    return Definitions::MessageStatusType::DECODED;
}

void WorkerPool::onReceivedWorkerMessage(std::vector<zmq::message_t> &frames)
{
    // message must hold the routing id of the worker and two more frames
    if (frames.size() != 3) {
        // warn the user
        const std::string warningMessage = "Pool " + this->getName()
                                           + " dropped a worker message of "
                                           + std::to_string(frames.size()) + " frames";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // worker must be one of the pool
    const std::map<std::vector<uint8_t>, size_t>::const_iterator iterator = this->workerIndexes.find(
        getFrameBytes(frames.at(0)));
    if (iterator == this->workerIndexes.cend()) {
        // warn the user
        const std::string warningMessage = "Pool " + this->getName()
                                           + " dropped a message of an unknown worker";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }
    const size_t workerIndex = iterator->second;
    const size_t selectorIndex = this->firstWorkerIndex + workerIndex;

    // READY gives credit, the count is 4 bytes of network order
    if (frames.at(1).to_string() == WORKER_READY_COMMAND
        && frames.at(2).size() == sizeof(uint32_t)) {
        const uint8_t *creditBytes = static_cast<const uint8_t *>(frames.at(2).data());
        const uint32_t credit = (static_cast<uint32_t>(creditBytes[0]) << 24)
                                | (static_cast<uint32_t>(creditBytes[1]) << 16)
                                | (static_cast<uint32_t>(creditBytes[2]) << 8)
                                | static_cast<uint32_t>(creditBytes[3]);
        this->workerSelector.addCredit(selectorIndex, credit);
        this->dispatchRequests();
        return;
    }

    // anything else is a response of the worker to the client of the first frame, which returns one credit
    this->workerSelector.setCompleted(selectorIndex);
    {
        const std::lock_guard<std::mutex> locker(this->counterMutex);
        ++this->answeredCounts.at(workerIndex);
    }
    [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
        = this->routerServer.sendResponse(getFrameBytes(frames.at(1)), getFrameBytes(frames.at(2)));
    this->dispatchRequests();
}

void WorkerPool::dispatchRequests()
{
    // a request of STICKY_KEY waits for its own worker, the others behind it may go first
    const bool sticky = this->workerSelector.getSelectionStrategyType()
                        == WorkerSelector::SelectionStrategyType::STICKY_KEY;

    // pass the requests in their order to the workers with credit
    size_t queueIndex = 0;
    while (queueIndex < this->queuedRequests.size()) {
        // request needs a worker with credit
        size_t selectorIndex = 0;
        if (!this->workerSelector.select(this->queuedRequests.at(queueIndex).key, selectorIndex)) {
            // without credit no worker takes any request, except for the keys of other workers
            if (!sticky) {
                return;
            }
            ++queueIndex;
            continue;
        }

        // take the request out of the queue
        const QueuedRequest queuedRequest = this->queuedRequests.at(queueIndex);
        this->queuedRequests.erase(this->queuedRequests.begin()
                                   + static_cast<std::ptrdiff_t>(queueIndex));

        // send it to the worker with the client routing id and the user id in front of the envelope
        const size_t workerIndex = selectorIndex - this->firstWorkerIndex;
        std::vector<zmq::message_t> frames;
        frames.emplace_back(this->workerRoutingIds.at(workerIndex).data(),
                            this->workerRoutingIds.at(workerIndex).size());
        frames.emplace_back(queuedRequest.routingId.data(), queuedRequest.routingId.size());
        frames.emplace_back(queuedRequest.userId.data(), queuedRequest.userId.size());
        frames.emplace_back(queuedRequest.envelopeBytes.data(), queuedRequest.envelopeBytes.size());
        const Definitions::SocketStatusType socketStatusType = this->backendSocket.send(frames,
                                                                                        true);
        if (socketStatusType == Definitions::SocketStatusType::SENT) {
            continue;
        }

        // warn the user, a worker that can not take a request is gone and keeps its credit used up
        const std::string warningMessage = "Pool " + this->getName()
                                           + " can not pass a request to worker "
                                           + std::to_string(workerIndex) + ": "
                                           + std::string(
                                               Definitions::fromSocketStatusType(socketStatusType));
        Utils::logWarning(warningMessage);

        // the client hears that it may try again
        [[maybe_unused]] const Definitions::SocketStatusType responseStatusType
            = this->routerServer
                  .sendResponse(queuedRequest.routingId,
                                getErrorResponseBytes(Definitions::MessageStatusType::BUSY,
                                                      queuedRequest.key,
                                                      this->getClock().getWallTime()));
    }
}

} // namespace netcom::WorkerPool
