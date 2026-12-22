#include "../include/LedgerServer.h"

#include <algorithm>
#include <fstream>
#include <numeric>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Utils.h"
#include "../../../patterns/include/WorkerSelector.h"
#include "../../../security/include/AccessPolicy.h"
#include "../../../security/include/CurveKeyPair.h"
#include "../../../security/include/CurveKeys.h"
#include "../../../security/include/KeyStore.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/LedgerAccess.h"
#include "../include/LedgerSettings.h"

namespace netcom::LedgerServer {

namespace {

/*
 * Get the socket options of a CURVE server socket in a ZAP domain.
 */
[[nodiscard]] SocketOptions::SocketOptions getServerOptions(
    const CurveKeyPair::CurveKeyPair &curveKeyPair, const std::string_view zapDomain)
{
    // the socket is the CURVE server and asks ZAP in its domain about every connection
    SocketOptions::SocketOptions socketOptions;
    socketOptions.mechanismType = Definitions::MechanismType::CURVE;
    socketOptions.curveServer = true;
    socketOptions.curvePublicKey = curveKeyPair.publicKey;
    socketOptions.curveSecretKey = curveKeyPair.secretKey;
    socketOptions.zapDomain = std::string(zapDomain);

    // expose the options
    return socketOptions;
}

/*
 * Wipe the secret key of a key pair.
 */
void wipeKeyPair(CurveKeyPair::CurveKeyPair &curveKeyPair)
{
    // overwrite the buffer before it is freed
    std::fill(curveKeyPair.secretKey.begin(), curveKeyPair.secretKey.end(), '\0');
    curveKeyPair.secretKey.clear();
}

} // namespace

LedgerServer::LedgerServer(Context::Context &context,
                           const Clock::Clock &clock,
                           const LedgerServerOptions &ledgerServerOptions)
    : context(context)
    , clock(clock)
    , ledgerServerOptions(ledgerServerOptions)
    , ledgerWorker()
    , zapHandler()
    , workerPool()
    , auditPublisher()
{}

LedgerServer::~LedgerServer()
{
    // invoke clean up procedure
    this->close();
}

bool LedgerServer::open()
{
    // a server is opened once
    if (this->workerPool != nullptr) {
        return true;
    }

    // options of the worker, one connection for every thread and one for the maintenance
    LedgerWorker::LedgerWorkerOptions ledgerWorkerOptions;
    ledgerWorkerOptions.databasePath = this->ledgerServerOptions.databasePath;
    ledgerWorkerOptions.shardName = this->getShardName();
    ledgerWorkerOptions.connectionCount = this->ledgerServerOptions.workerCount + 1;
    ledgerWorkerOptions.synchronousType = this->ledgerServerOptions.synchronousType;
    ledgerWorkerOptions.maximumPageCount = this->ledgerServerOptions.maximumPageCount;
    ledgerWorkerOptions.secured = this->ledgerServerOptions.secured;
    ledgerWorkerOptions.shardCount = this->ledgerServerOptions.shardCount > 0
                                         ? this->ledgerServerOptions.shardCount
                                         : this->ledgerServerOptions.shardIndex + 1;

    // a secured server loads its key pair, the allow-list and the session key before anything starts
    CurveKeyPair::CurveKeyPair curveKeyPair;
    AccessPolicy::AccessPolicy accessPolicy;
    if (this->ledgerServerOptions.secured) {
        const KeyStore::KeyStore keyStore(this->ledgerServerOptions.keyDirectory);
        const CurveKeys::KeyStatusType keyStatusType
            = keyStore.loadKeyPair(this->ledgerServerOptions.keyName, curveKeyPair);
        if (keyStatusType != CurveKeys::KeyStatusType::VALID) {
            // warn the user
            const std::string warningMessage = "LedgerServer can not load the key pair "
                                               + this->ledgerServerOptions.keyName + ": "
                                               + std::string(
                                                   CurveKeys::fromKeyStatusType(keyStatusType));
            Utils::logWarning(warningMessage);
            return false;
        }

        // a missing allow-list is refused here, whereas the reader takes it as an empty list
        const std::string accessListPath = LedgerAccess::getAccessListPath(
            this->ledgerServerOptions.keyDirectory);
        std::vector<LedgerAccess::AccessEntry> accessEntries;
        if (!std::ifstream(accessListPath, std::ios::in | std::ios::binary).is_open()
            || !LedgerAccess::readAccessList(accessListPath, accessEntries)
            || !LedgerAccess::getAccessPolicy(keyStore,
                                              accessEntries,
                                              accessPolicy,
                                              ledgerWorkerOptions.roles)) {
            // warn the user
            const std::string warningMessage = "LedgerServer needs the allow-list "
                                               + accessListPath;
            Utils::logWarning(warningMessage);
            wipeKeyPair(curveKeyPair);
            return false;
        }
        if (!LedgerAccess::readSessionKey(LedgerAccess::getSessionKeyPath(
                                              this->ledgerServerOptions.keyDirectory),
                                          ledgerWorkerOptions.sessionKey)) {
            wipeKeyPair(curveKeyPair);
            return false;
        }
    }

    // the worker opens the database
    this->ledgerWorker.reset(new LedgerWorker::LedgerWorker(this->clock, ledgerWorkerOptions));
    if (!this->ledgerWorker->open()) {
        wipeKeyPair(curveKeyPair);
        this->close();
        return false;
    }

    // ZAP must run before the first bind, else libzmq lets every CURVE client that knows the server key in
    if (this->ledgerServerOptions.secured) {
        this->zapHandler.reset(new ZapHandler::ZapHandler(this->context, this->clock, accessPolicy));
        if (!this->zapHandler->start()) {
            wipeKeyPair(curveKeyPair);
            this->close();
            return false;
        }
    }

    // the frontend of the pool is the CURVE server of the clients
    SocketOptions::SocketOptions frontendOptions;
    SocketOptions::SocketOptions auditOptions;
    if (this->ledgerServerOptions.secured) {
        frontendOptions = getServerOptions(curveKeyPair, LedgerSettings::LEDGER_ZAP_DOMAIN);
        auditOptions = getServerOptions(curveKeyPair, LedgerSettings::AUDIT_ZAP_DOMAIN);
    }
    wipeKeyPair(curveKeyPair);
    this->workerPool.reset(
        new WorkerPool::WorkerPool(this->context,
                                   this->clock,
                                   "ledger-" + this->getShardName(),
                                   *this->ledgerWorker,
                                   this->ledgerServerOptions.endpoint,
                                   this->ledgerServerOptions.workerCount,
                                   WorkerSelector::SelectionStrategyType::ROUND_ROBIN,
                                   this->ledgerServerOptions.seed,
                                   frontendOptions));
    if (!this->workerPool->start()) {
        this->close();
        return false;
    }

    // the audit feed publishes the outbox of the shard
    if (!this->ledgerServerOptions.auditEndpoint.empty()) {
        this->auditPublisher.reset(
            new AuditPublisher::AuditPublisher(this->context,
                                               this->clock,
                                               this->ledgerServerOptions.databasePath,
                                               this->getShardName(),
                                               this->ledgerServerOptions.auditEndpoint,
                                               auditOptions));
        if (!this->auditPublisher->start()) {
            this->close();
            return false;
        }
    }

    // server opened successfully
    return true;
}

void LedgerServer::close()
{
    // the publisher and the pool stop before the handler that they use
    if (this->auditPublisher != nullptr) {
        this->auditPublisher->stop();
    }
    if (this->workerPool != nullptr) {
        this->workerPool->stop();
    }
    this->auditPublisher.reset(nullptr);
    this->workerPool.reset(nullptr);
    if (this->zapHandler != nullptr) {
        this->zapHandler->stop();
    }
    this->zapHandler.reset(nullptr);

    // close the database after the threads ended
    if (this->ledgerWorker != nullptr) {
        this->ledgerWorker->close();
    }
    this->ledgerWorker.reset(nullptr);
}

void LedgerServer::maintain()
{
    // the worker prunes and probes
    if (this->ledgerWorker != nullptr) {
        this->ledgerWorker->maintain();
    }
}

std::string LedgerServer::getEndpoint() const
{
    // a server that is not opened has no endpoint
    if (this->workerPool == nullptr) {
        return {};
    }

    // expose the bound endpoint
    return this->workerPool->getFrontendEndpoint();
}

std::string LedgerServer::getAuditEndpoint() const
{
    // a server without a feed has no endpoint
    if (this->auditPublisher == nullptr) {
        return {};
    }

    // expose the bound endpoint
    return this->auditPublisher->getEndpoint();
}

std::string LedgerServer::getShardName() const
{
    // expose the name of the shard
    return std::string(LedgerSettings::SHARD_NAME_PREFIX)
           + std::to_string(this->ledgerServerOptions.shardIndex);
}

std::vector<ControlMessages::ControlStatistic> LedgerServer::getControlStatistics() const
{
    // the counters of the worker
    std::vector<ControlMessages::ControlStatistic> controlStatistics;
    if (this->ledgerWorker != nullptr) {
        controlStatistics.push_back({"requests", this->ledgerWorker->getRequestCount()});
        controlStatistics.push_back({"posted", this->ledgerWorker->getPostedCount()});
        controlStatistics.push_back({"replayed", this->ledgerWorker->getReplayedCount()});
        controlStatistics.push_back({"stale", this->ledgerWorker->getStaleCount()});
        controlStatistics.push_back({"unauthorised", this->ledgerWorker->getUnauthorisedCount()});
        controlStatistics.push_back({"malformed", this->ledgerWorker->getMalformedCount()});
        const uint64_t storageFullFlag = this->ledgerWorker->getStorageFull() ? 1 : 0;
        controlStatistics.push_back({"storage_full", storageFullFlag});
    }

    // the counters of ZAP
    if (this->zapHandler != nullptr) {
        controlStatistics.push_back({"zap_allowed", this->zapHandler->getAllowedCount()});
        controlStatistics.push_back({"zap_denied", this->zapHandler->getDeniedCount()});
        controlStatistics.push_back({"zap_malformed", this->zapHandler->getMalformedCount()});
    }

    // the counters of the pool
    if (this->workerPool != nullptr) {
        const std::vector<uint64_t> answeredCounts = this->workerPool->getAnsweredCounts();
        const uint64_t answeredCount = std::accumulate(answeredCounts.cbegin(),
                                                       answeredCounts.cend(),
                                                       static_cast<uint64_t>(0));
        controlStatistics.push_back({"answered", answeredCount});
    }

    // the counters of the audit feed
    if (this->auditPublisher != nullptr) {
        controlStatistics.push_back({"audit_published", this->auditPublisher->getPublishedCount()});
    }

    // expose the counters
    return controlStatistics;
}

const LedgerWorker::LedgerWorker &LedgerServer::getLedgerWorker() const
{
    // expose the worker
    return *this->ledgerWorker;
}

uint64_t LedgerServer::getAllowedCount() const
{
    // a server without ZAP allows by itself
    if (this->zapHandler == nullptr) {
        return 0;
    }

    // expose the counter
    return this->zapHandler->getAllowedCount();
}

uint64_t LedgerServer::getDeniedCount() const
{
    // a server without ZAP denies nothing
    if (this->zapHandler == nullptr) {
        return 0;
    }

    // expose the counter
    return this->zapHandler->getDeniedCount();
}

} // namespace netcom::LedgerServer
