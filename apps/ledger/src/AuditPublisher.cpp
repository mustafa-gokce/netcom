#include "../include/AuditPublisher.h"

#include <algorithm>
#include <fstream>

#include "../../../core/include/Endpoint.h"
#include "../../../core/include/Utils.h"
#include "../include/LedgerDefinitions.h"
#include "../include/LedgerMessages.h"
#include "../include/LedgerSettings.h"

namespace netcom::AuditPublisher {

namespace {

/*
 * Get the audit sequence of a record, 0 for a record that does not decode.
 */
[[nodiscard]] uint64_t getRecordSequence(const LedgerMessages::AuditRecord &auditRecord)
{
    // record and its entry must decode
    const std::vector<uint8_t> &entryBytes = auditRecord.getEntryBytes();
    const LedgerMessages::AuditEntry auditEntry(entryBytes.data(), entryBytes.size());
    if (!auditRecord.getValid() || !auditEntry.getValid()) {
        return 0;
    }

    // expose the sequence
    return auditEntry.getSequence();
}

} // namespace

AuditPublisher::AuditPublisher(Context::Context &context,
                               const Clock::Clock &clock,
                               const std::string &databasePath,
                               const std::string &shardName,
                               const std::string &endpoint,
                               const SocketOptions::SocketOptions &socketOptions)
    : GenericWorker::GenericWorker(context, clock, "audit-publisher-" + shardName)
    , databasePath(databasePath)
    , shardName(shardName)
    , endpoint(endpoint)
    , socketOptions(socketOptions)
    , ledgerDatabase()
    , publisher()
    , endpointMutex()
    , boundEndpoint()
    , publishedSequence(0)
    , publishedCount(0)
    , lastPollTime(std::chrono::milliseconds::zero())
    , lastHeadTime(std::chrono::milliseconds::zero())
    , publishedHash()
    , publisherIndex(0)
    , pollFailed(false)
{}

AuditPublisher::~AuditPublisher()
{
    // the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

std::string AuditPublisher::getEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->endpointMutex);
    return this->boundEndpoint;
}

uint64_t AuditPublisher::getPublishedSequence() const
{
    // expose the sequence
    return this->publishedSequence;
}

uint64_t AuditPublisher::getPublishedCount() const
{
    // expose the count
    return this->publishedCount;
}

bool AuditPublisher::openSockets(Reactor::Reactor &reactor)
{
    // a database that does not exist is a mistake of the setup, the open would create an empty one
    const std::ifstream databaseStream(this->databasePath, std::ios::in | std::ios::binary);
    if (!databaseStream.is_open()) {
        // warn the user
        const std::string warningMessage = "Audit publisher of " + this->shardName
                                           + " finds no database " + this->databasePath;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // the publisher reads the outbox through a connection of its own
    this->ledgerDatabase.reset(
        new LedgerDatabase::LedgerDatabase(this->databasePath,
                                           this->shardName,
                                           LedgerDefinitions::SynchronousType::FULL,
                                           0));
    const LedgerDatabase::DatabaseStatusType databaseStatusType = this->ledgerDatabase->open();
    if (databaseStatusType != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
        // warn the user
        const std::string warningMessage = "Audit publisher of " + this->shardName
                                           + " can not open its database " + this->databasePath
                                           + " ("
                                           + std::string(LedgerDatabase::fromDatabaseStatusType(
                                               databaseStatusType))
                                           + ")";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // the feed starts at the head of the outbox, older records reach a follower by range requests
    uint64_t headSequence = 0;
    std::vector<uint8_t> headHash;
    if (this->ledgerDatabase->getAuditHead(headSequence, headHash)
        != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
        // warn the user
        const std::string warningMessage = "Audit publisher of " + this->shardName
                                           + " can not read the head of its outbox";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }
    this->publishedSequence = headSequence;
    this->publishedHash = headHash;
    this->publishedCount = 0;
    this->lastPollTime = std::chrono::milliseconds::zero();
    this->lastHeadTime = std::chrono::milliseconds::zero();
    this->pollFailed = false;

    // the feed is an XPUB socket, so the subscriptions reach the publisher
    this->publisher.reset(new Publisher::Publisher(this->getContext(),
                                                   this->getClock(),
                                                   "audit-feed-" + this->shardName,
                                                   Definitions::SocketType::XPUB,
                                                   false));
    if (this->publisher->open(this->endpoint, this->socketOptions)
        != Definitions::SocketStatusType::BOUND) {
        // warn the user
        const std::string warningMessage = "Audit publisher of " + this->shardName
                                           + " can not bind " + this->endpoint;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }
    this->publisherIndex = reactor.addSocket(this->publisher->getSocket());

    // keep the endpoint with the port of the system
    {
        const std::lock_guard<std::mutex> locker(this->endpointMutex);
        this->boundEndpoint = this->publisher->getEndpoint();
    }

    // notify the user
    const std::string debugMessage = "Audit publisher of " + this->shardName + " serves "
                                     + this->boundEndpoint + " from record "
                                     + std::to_string(headSequence + 1);
    Utils::logDebug(debugMessage);

    // sockets opened successfully
    return true;
}

void AuditPublisher::closeSockets()
{
    /*
     * Unbind an in-process endpoint before the close.
     * NOTE: libzmq frees an in-process endpoint only a moment after the close of its socket.
     */
    if (this->publisher != nullptr && this->publisher->getSocket().getOpened()
        && !this->getContext().getShutDown()
        && Endpoint::isInprocEndpoint(this->publisher->getSocket().getLastEndpoint())) {
        [[maybe_unused]] const Definitions::SocketStatusType unbindStatusType
            = this->publisher->getSocket().unbind(this->publisher->getSocket().getLastEndpoint());
    }

    // close the publisher and the connection in the thread that owns them
    if (this->publisher != nullptr) {
        this->publisher->close();
    }
    this->publisher.reset(nullptr);
    if (this->ledgerDatabase != nullptr) {
        this->ledgerDatabase->close();
    }
    this->ledgerDatabase.reset(nullptr);

    // forget the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->endpointMutex);
    this->boundEndpoint.clear();
}

void AuditPublisher::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // only the subscriptions of the feed arrive
    if (socketIndex != this->publisherIndex || this->publisher == nullptr) {
        return;
    }

    // keep track of the subscriptions
    this->publisher->onReceivedMessage(frames);
}

void AuditPublisher::maintain(const std::chrono::milliseconds currentTime)
{
    // publisher must be open
    if (this->publisher == nullptr || this->ledgerDatabase == nullptr) {
        return;
    }
    const std::string topic = std::string(LedgerDefinitions::AUDIT_TOPIC_PREFIX) + this->shardName;

    // poll the outbox for the committed records after the published one
    if (currentTime - this->lastPollTime >= LedgerSettings::AUDIT_POLL_PERIOD_MSEC) {
        this->lastPollTime = currentTime;
        std::vector<LedgerMessages::AuditRecord> auditRecords;
        const LedgerDatabase::DatabaseStatusType databaseStatusType
            = this->ledgerDatabase
                  ->getAuditRecords(this->publishedSequence + 1,
                                    LedgerSettings::MAXIMUM_BUFFERED_AUDIT_RECORD_COUNT,
                                    auditRecords);
        if (databaseStatusType != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            // warn the user once for a run of failed polls
            if (!this->pollFailed) {
                const std::string warningMessage
                    = "Audit publisher of " + this->shardName + " can not read its outbox ("
                      + std::string(LedgerDatabase::fromDatabaseStatusType(databaseStatusType))
                      + ")";
                Utils::logWarning(warningMessage);
            }
            this->pollFailed = true;
        } else {
            this->pollFailed = false;
        }

        // publish the records in order, a record that stays unsent is sent by the next poll
        size_t recordIndex = 0;
        while (!this->pollFailed && recordIndex < auditRecords.size()) {
            const LedgerMessages::AuditRecord &auditRecord = auditRecords.at(recordIndex);
            if (getRecordSequence(auditRecord) != this->publishedSequence + 1
                || this->publisher->publish(topic,
                                            LedgerDefinitions::fromLedgerMessageType(
                                                LedgerDefinitions::LedgerMessageType::AUDIT_RECORD),
                                            auditRecord.getBytes())
                       != Definitions::SocketStatusType::SENT) {
                break;
            }
            ++this->publishedSequence;
            ++this->publishedCount;
            this->publishedHash = auditRecord.getRecordHash();
            ++recordIndex;
        }
    }

    // publish the head of the published records for a follower that lost the tail
    if (currentTime - this->lastHeadTime >= LedgerSettings::AUDIT_HEAD_PERIOD_MSEC) {
        this->lastHeadTime = currentTime;
        const LedgerMessages::AuditHead auditHead(this->shardName,
                                                  this->publishedSequence,
                                                  this->publishedHash);
        if (auditHead.getValid()) {
            [[maybe_unused]] const Definitions::SocketStatusType publishStatusType
                = this->publisher->publish(topic,
                                           LedgerDefinitions::fromLedgerMessageType(
                                               LedgerDefinitions::LedgerMessageType::AUDIT_HEAD),
                                           auditHead.getBytes());
        }
    }
}

} // namespace netcom::AuditPublisher
