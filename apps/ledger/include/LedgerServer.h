#ifndef NETCOM_LEDGER_SERVER_H
#define NETCOM_LEDGER_SERVER_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../../../core/include/Clock.h"
#include "../../../message/include/ControlMessages.h"
#include "../../../patterns/include/WorkerPool.h"
#include "../../../security/include/ZapHandler.h"
#include "../../../transport/include/Context.h"
#include "../include/AuditPublisher.h"
#include "../include/LedgerDefinitions.h"
#include "../include/LedgerWorker.h"

namespace netcom::LedgerServer {

/*
 * Options of a ledger server, what the command line of netcom_ledger_server gives.
 */
struct LedgerServerOptions
{
    std::string endpoint;      // endpoint of the requests, tcp://127.0.0.1:* binds a free port
    std::string auditEndpoint; // endpoint of the audit feed, empty for none
    std::string databasePath;  // database file of the shard
    size_t shardIndex = 0;     // index of the shard, its name is "shard-<index>"
    size_t workerCount = 1;    // worker threads of the pool
    LedgerDefinitions::SynchronousType synchronousType
        = LedgerDefinitions::SynchronousType::FULL; // synchronous mode of the WAL
    uint64_t maximumPageCount = 0;                  // page limit of the database file, 0 for none
    bool secured = true;      // CURVE, ZAP and sessions; false is the explicit lab mode
    std::string keyDirectory; // directory of the key files, the allow-list and the session key
    std::string keyName;      // name of the key pair of the server
    uint32_t seed = 0;        // seed of the worker selection
    size_t shardCount = 0;    // shards of the service, 0 for the shards up to this one
};

class LedgerServer final
{
public:
    /*
     * One shard of the ledger service: a ZapHandler, a WorkerPool of LedgerWorker threads and an AuditPublisher.
     * A secured server loads its key pair, the allow-list and the session key of the key directory.
     * It refuses to open when one of them is missing or malformed.
     * The request socket is a CURVE server in the ZAP domain "ledger", the audit feed one in the domain "ledger-audit".
     * The ZapHandler binds the one ZAP endpoint of the context, so every server needs a context of its own.
     * A revoked key is refused from the next start of the server on.
     */
    explicit LedgerServer(Context::Context &context,
                          const Clock::Clock &clock,
                          const LedgerServerOptions &ledgerServerOptions);
    ~LedgerServer();

    // delete copy constructor and copy assignment operator
    LedgerServer(const LedgerServer &) = delete;
    LedgerServer &operator=(const LedgerServer &) = delete;

    // delete move constructor and move assignment operator
    LedgerServer(LedgerServer &&) = delete;
    LedgerServer &operator=(LedgerServer &&) = delete;

public:
    /*
     * Load the keys, open the database and start the ZAP handler, the worker pool and the audit publisher.
     * Get false with a warning when any part fails; what started is stopped again.
     */
    [[nodiscard]] bool open();

    /*
     * Stop the audit publisher, the worker pool and the ZAP handler, then close the database.
     */
    void close();

    /*
     * Maintain the server from the thread of its owner.
     */
    void maintain();

public:
    /*
     * Get the bound endpoint of the requests, empty before the open.
     */
    [[nodiscard]] std::string getEndpoint() const;

    /*
     * Get the bound endpoint of the audit feed, empty without a feed.
     */
    [[nodiscard]] std::string getAuditEndpoint() const;

    /*
     * Get the name of the shard.
     */
    [[nodiscard]] std::string getShardName() const;

    /*
     * Get the counters of the server for the STATISTICS answer of the control endpoint.
     */
    [[nodiscard]] std::vector<ControlMessages::ControlStatistic> getControlStatistics() const;

    /*
     * Get the request handling of an opened server.
     */
    [[nodiscard]] const LedgerWorker::LedgerWorker &getLedgerWorker() const;

    /*
     * Get the number of connections that ZAP allowed.
     */
    [[nodiscard]] uint64_t getAllowedCount() const;

    /*
     * Get the number of connections that ZAP denied.
     */
    [[nodiscard]] uint64_t getDeniedCount() const;

private:
    Context::Context &context;                                // reference for context
    const Clock::Clock &clock;                                // reference for clock
    const LedgerServerOptions ledgerServerOptions;            // options of the server
    std::unique_ptr<LedgerWorker::LedgerWorker> ledgerWorker; // request handling, created at the open
    std::unique_ptr<ZapHandler::ZapHandler> zapHandler;       // ZAP handler of a secured server
    std::unique_ptr<WorkerPool::WorkerPool> workerPool;       // worker threads of the requests
    std::unique_ptr<AuditPublisher::AuditPublisher> auditPublisher; // publisher of the audit feed
};

} // namespace netcom::LedgerServer

#endif // NETCOM_LEDGER_SERVER_H
