#ifndef NETCOM_WORKER_POOL_H
#define NETCOM_WORKER_POOL_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../core/include/Clock.h"
#include "../../core/include/Definitions.h"
#include "../../transport/include/Context.h"
#include "../../transport/include/GenericWorker.h"
#include "../../transport/include/Reactor.h"
#include "../../transport/include/Socket.h"
#include "../../transport/include/SocketOptions.h"
#include "../include/RouterServer.h"
#include "../include/ServerHandler.h"
#include "../include/WorkerSelector.h"

namespace netcom::WorkerPool {

constexpr std::string_view WORKER_READY_COMMAND
    = "READY"; // first frame of the credit message of a worker

/*
 * Request that waits in the broker for a worker with credit.
 */
struct QueuedRequest
{
    std::vector<uint8_t> routingId;     // routing id of the client
    std::vector<uint8_t> envelopeBytes; // envelope of the request
    std::string userId;                 // user id that ZAP gave the client
    uint64_t key = 0;                   // key of STICKY_KEY, the request id of the request
};

class PoolWorker final : public GenericWorker::GenericWorker
{
public:
    /*
     * Worker thread of a worker pool with a DEALER to the inproc ROUTER of the broker.
     * It sends its credit first, every response returns one credit to the broker, the handler runs in its thread.
     * The routing id of its DEALER is its name, so the broker knows which worker answered.
     */
    explicit PoolWorker(Context::Context &context,
                        const Clock::Clock &clock,
                        std::string_view name,
                        ServerHandler::ServerHandler &serverHandler,
                        const std::string &backendEndpoint,
                        uint32_t credit);
    ~PoolWorker() final;

    // delete copy constructor and copy assignment operator
    PoolWorker(const PoolWorker &) = delete;
    PoolWorker &operator=(const PoolWorker &) = delete;

    // delete move constructor and move assignment operator
    PoolWorker(PoolWorker &&) = delete;
    PoolWorker &operator=(PoolWorker &&) = delete;

protected:
    /*
     * Open the DEALER in the thread of the worker, connect it and send the credit.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the DEALER in the thread of the worker.
     */
    void closeSockets() final;

    /*
     * Hand a request of the broker to the handler and send the response back with one credit.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Check the timers, the worker has none.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    ServerHandler::ServerHandler &serverHandler; // reference for server handler
    const std::string backendEndpoint;           // inproc endpoint of the broker
    const uint32_t credit;                       // requests that the worker takes at once
    Socket::Socket workerSocket;                 // DEALER socket to the broker
};

class WorkerPool final : public GenericWorker::GenericWorker,
                         public netcom::ServerHandler::ServerHandler
{
public:
    /*
     * In-process load-balancing broker: a router server in front, an inproc ROUTER behind and N worker threads.
     * The broker thread starts and stops the workers, so their thread pipes stay in one thread.
     * The handler runs in several worker threads at once and must be safe for that.
     * The handler answers at once, a worker turns DECODED with an empty response into an error response.
     * Requests wait in the broker up to the maximum pending requests of Settings, later ones get BUSY.
     * The frontend options reach the socket of the clients, such as the CURVE server keys and the limits (added in L064).
     */
    explicit WorkerPool(
        Context::Context &context,
        const Clock::Clock &clock,
        std::string_view name,
        netcom::ServerHandler::ServerHandler &serverHandler,
        const std::string &frontendEndpoint,
        size_t workerCount,
        WorkerSelector::SelectionStrategyType selectionStrategyType,
        uint32_t seed,
        const SocketOptions::SocketOptions &frontendOptions = SocketOptions::SocketOptions());
    ~WorkerPool() final;

    // delete copy constructor and copy assignment operator
    WorkerPool(const WorkerPool &) = delete;
    WorkerPool &operator=(const WorkerPool &) = delete;

    // delete move constructor and move assignment operator
    WorkerPool(WorkerPool &&) = delete;
    WorkerPool &operator=(WorkerPool &&) = delete;

public:
    /*
     * Get the bound frontend endpoint with the port of the system, empty while the pool does not run.
     */
    [[nodiscard]] std::string getFrontendEndpoint() const;

    /*
     * Get the number of requests that each worker answered, by worker index.
     */
    [[nodiscard]] std::vector<uint64_t> getAnsweredCounts() const;

protected:
    /*
     * Open the frontend and the backend in the broker thread and start the workers.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Stop the workers and close the sockets in the broker thread, the inproc endpoints are free again at once.
     */
    void closeSockets() final;

    /*
     * Hand a message of the frontend to the router server, or a message of a worker to its client.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Check the timers of the router server.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

    /*
     * Queue a request of the router server and pass it to a worker with credit.
     */
    [[nodiscard]] Definitions::MessageStatusType onReceivedRequest(
        const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response) final;

private:
    /*
     * Handle a message of a worker: its credit with READY, or a response that returns one credit.
     */
    void onReceivedWorkerMessage(std::vector<zmq::message_t> &frames);

    /*
     * Pass queued requests to workers while one has credit.
     */
    void dispatchRequests();

private:
    netcom::ServerHandler::ServerHandler &serverHandler;  // reference for server handler
    const std::string frontendEndpoint;                   // endpoint of the frontend
    const SocketOptions::SocketOptions frontendOptions;   // options of the frontend socket
    const std::string backendEndpoint;                    // inproc endpoint of the backend
    const size_t workerCount;                             // number of workers
    RouterServer::RouterServer routerServer;              // frontend of the clients
    Socket::Socket backendSocket;                         // ROUTER socket of the workers
    WorkerSelector::WorkerSelector workerSelector;        // selection of the next worker
    std::vector<std::unique_ptr<PoolWorker>> poolWorkers; // worker threads
    std::map<std::vector<uint8_t>, size_t> workerIndexes; // worker index by routing id
    std::vector<std::vector<uint8_t>> workerRoutingIds;   // routing id by worker index
    std::deque<QueuedRequest> queuedRequests;             // requests that wait for credit
    size_t firstWorkerIndex;                              // index of worker 0 in the selector
    size_t frontendIndex;                                 // reactor index of the frontend
    size_t backendIndex;                                  // reactor index of the backend
    mutable std::mutex counterMutex;                      // lock of the endpoint and the counters
    std::string boundFrontendEndpoint;                    // bound frontend endpoint
    std::vector<uint64_t> answeredCounts;                 // answered requests by worker index
};

} // namespace netcom::WorkerPool

#endif // NETCOM_WORKER_POOL_H
