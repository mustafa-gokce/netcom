#include "../include/AuditFollower.h"

#include <algorithm>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <utility>

#include "../../../core/include/Utils.h"
#include "../../../security/include/Crypto.h"
#include "../../../security/include/CurveKeyPair.h"
#include "../../../security/include/CurveKeys.h"
#include "../../../security/include/KeyStore.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/LedgerClient.h"
#include "../include/LedgerDefinitions.h"
#include "../include/LedgerSettings.h"

namespace netcom::AuditFollower {

namespace {

/*
 * Get the name of a shard.
 */
[[nodiscard]] std::string getShardName(const size_t shardIndex)
{
    // expose the name
    return std::string(LedgerSettings::SHARD_NAME_PREFIX) + std::to_string(shardIndex);
}

/*
 * Get the topic of the audit feed of a shard.
 */
[[nodiscard]] std::string getTopic(const size_t shardIndex)
{
    // expose the topic
    return std::string(LedgerDefinitions::AUDIT_TOPIC_PREFIX) + getShardName(shardIndex);
}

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

/*
 * Find the shard of a topic.
 */
[[nodiscard]] bool getShardIndexWithTopic(const std::string &topic,
                                          const size_t shardCount,
                                          size_t &shardIndex)
{
    // topic must be the feed of a shard that is followed
    size_t index = 0;
    while (index < shardCount) {
        if (topic == getTopic(index)) {
            shardIndex = index;
            return true;
        }
        ++index;
    }

    // no shard publishes on the topic
    return false;
}

} // namespace

std::string_view fromAuditOptionType(const AuditOptionType auditOptionType)
{
    switch (auditOptionType) {
    case AuditOptionType::FOLLOW: {
        return {"--follow"};
    }
    case AuditOptionType::SERVER: {
        return {"--server"};
    }
    case AuditOptionType::SHARDS: {
        return {"--shards"};
    }
    case AuditOptionType::STORE: {
        return {"--store"};
    }
    case AuditOptionType::KEYS: {
        return {"--keys"};
    }
    case AuditOptionType::NAME: {
        return {"--name"};
    }
    case AuditOptionType::SERVER_KEY: {
        return {"--server-key"};
    }
    case AuditOptionType::INSECURE: {
        return {"--insecure"};
    }
    case AuditOptionType::SEED: {
        return {"--seed"};
    }
    case AuditOptionType::UNKNOWN:
    default: {
        return {};
    }
    }
}

AuditOptionType toAuditOptionType(const std::string_view auditOptionType)
{
    if (auditOptionType == std::string_view("--follow")) {
        return AuditOptionType::FOLLOW;
    }
    if (auditOptionType == std::string_view("--server")) {
        return AuditOptionType::SERVER;
    }
    if (auditOptionType == std::string_view("--shards")) {
        return AuditOptionType::SHARDS;
    }
    if (auditOptionType == std::string_view("--store")) {
        return AuditOptionType::STORE;
    }
    if (auditOptionType == std::string_view("--keys")) {
        return AuditOptionType::KEYS;
    }
    if (auditOptionType == std::string_view("--name")) {
        return AuditOptionType::NAME;
    }
    if (auditOptionType == std::string_view("--server-key")) {
        return AuditOptionType::SERVER_KEY;
    }
    if (auditOptionType == std::string_view("--insecure")) {
        return AuditOptionType::INSECURE;
    }
    if (auditOptionType == std::string_view("--seed")) {
        return AuditOptionType::SEED;
    }
    return AuditOptionType::UNKNOWN;
}

void addAuditOptions(CommandLine::CommandLine &commandLine, const std::string_view defaultStorePath)
{
    // options of the program
    static constexpr uint64_t defaultShards = 1;
    static constexpr uint64_t minimumShards = 1;
    static constexpr uint64_t maximumShards = LedgerSettings::MAXIMUM_SHARD_COUNT;
    static constexpr uint64_t defaultSeed = 1;
    static constexpr uint64_t minimumSeed = 0;
    static constexpr uint64_t maximumSeed = std::numeric_limits<uint32_t>::max();
    commandLine.addTextOption(fromAuditOptionType(AuditOptionType::FOLLOW),
                              "LIST",
                              "audit feeds of the shards as ENDPOINT,... in shard order, port 5572 "
                              "plus the shard without it",
                              std::string());
    commandLine.addTextOption(
        fromAuditOptionType(AuditOptionType::SERVER),
        "LIST",
        "endpoints of the shards as ENDPOINT,... or N=ENDPOINT,..., the port table without it",
        std::string());
    commandLine.addNumberOption(fromAuditOptionType(AuditOptionType::SHARDS),
                                "N",
                                "number of shards to follow",
                                defaultShards,
                                minimumShards,
                                maximumShards);
    commandLine.addTextOption(fromAuditOptionType(AuditOptionType::STORE),
                              "FILE",
                              "journal of the verified audit records",
                              defaultStorePath);
    commandLine.addTextOption(fromAuditOptionType(AuditOptionType::KEYS),
                              "DIR",
                              "directory of the key files, the allow-list and the session key",
                              LedgerSettings::DEFAULT_KEY_DIRECTORY);
    commandLine.addTextOption(fromAuditOptionType(AuditOptionType::NAME),
                              "NAME",
                              "name of the key pair of the auditor",
                              LedgerSettings::AUDITOR_KEY_NAME);
    commandLine
        .addTextOption(fromAuditOptionType(AuditOptionType::SERVER_KEY),
                       "NAME",
                       "name of the public key of the servers, server-next during a rotation",
                       LedgerSettings::SERVER_KEY_NAME);
    commandLine.addFlag(fromAuditOptionType(AuditOptionType::INSECURE),
                        "lab mode without CURVE, ZAP and sessions, never for real money");
    commandLine.addNumberOption(fromAuditOptionType(AuditOptionType::SEED),
                                "N",
                                "seed of the retry jitter",
                                defaultSeed,
                                minimumSeed,
                                maximumSeed);
}

bool getAuditFollowerOptions(const CommandLine::CommandLine &commandLine,
                             AuditFollowerOptions &auditFollowerOptions,
                             std::string &reason)
{
    // the feeds come from the option, or from the port table for the shards
    std::vector<std::string> followEndpoints = commandLine.getTextList(
        fromAuditOptionType(AuditOptionType::FOLLOW));
    const size_t shardCount = followEndpoints.empty()
                                  ? static_cast<size_t>(commandLine.getNumber(
                                        fromAuditOptionType(AuditOptionType::SHARDS)))
                                  : followEndpoints.size();
    if (commandLine.getGiven(fromAuditOptionType(AuditOptionType::SHARDS))
        && !followEndpoints.empty()
        && static_cast<size_t>(commandLine.getNumber(fromAuditOptionType(AuditOptionType::SHARDS)))
               != shardCount) {
        reason = "--follow names " + std::to_string(shardCount)
                 + " feeds, --shards says another number";
        return false;
    }
    if (followEndpoints.empty()) {
        followEndpoints = LedgerClient::getDefaultAuditEndpoints(shardCount);
    }

    // the request endpoints of the shards fill the gaps of the feeds
    const std::string serverText = commandLine.getText(fromAuditOptionType(AuditOptionType::SERVER));
    std::string serverReason;
    if (serverText.empty()) {
        auditFollowerOptions.serverEndpoints = LedgerClient::getDefaultShardEndpoints(shardCount);
    } else if (!LedgerClient::parseShardEndpoints(serverText,
                                                  shardCount,
                                                  auditFollowerOptions.serverEndpoints,
                                                  serverReason)) {
        reason = "--server: " + serverReason;
        return false;
    }

    // the follower takes the records of the feeds into its store
    auditFollowerOptions.followEndpoints = followEndpoints;
    auditFollowerOptions.storePath = commandLine.getText(
        fromAuditOptionType(AuditOptionType::STORE));
    auditFollowerOptions.secured = !commandLine.getFlag(
        fromAuditOptionType(AuditOptionType::INSECURE));
    auditFollowerOptions.keyDirectory = commandLine.getText(
        fromAuditOptionType(AuditOptionType::KEYS));
    auditFollowerOptions.keyName = commandLine.getText(fromAuditOptionType(AuditOptionType::NAME));
    auditFollowerOptions.serverKeyName = commandLine.getText(
        fromAuditOptionType(AuditOptionType::SERVER_KEY));
    auditFollowerOptions.seed = static_cast<uint32_t>(
        commandLine.getNumber(fromAuditOptionType(AuditOptionType::SEED)));
    return true;
}

AuditFollower::AuditFollower(Context::Context &context,
                             const Clock::Clock &clock,
                             const AuditFollowerOptions &auditFollowerOptions)
    : GenericWorker::GenericWorker(context, clock, "audit-follower")
    , auditFollowerOptions(auditFollowerOptions)
    , auditStore()
    , auditChains()
    , subscribers()
    , rangeCollectors()
    , rangeClients()
    , waitingRecords()
    , socketShardIndexes()
    , rangeSockets()
    , brokenShards()
    , rangeWanted()
    , rangePending()
    , storeFailed(false)
    , storeFailedTime(std::chrono::milliseconds::zero())
    , headSequences(auditFollowerOptions.followEndpoints.size())
    , storedCount(0)
    , filledCount(0)
    , brokenCount(0)
{}

AuditFollower::~AuditFollower()
{
    // the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

void AuditFollower::onReceivedPublication(const std::string &topic,
                                          const Envelope::Envelope &envelope)
{
    // topic must be the feed of a shard that is followed and not broken
    size_t shardIndex = 0;
    if (!getShardIndexWithTopic(topic, this->auditChains.size(), shardIndex)
        || this->brokenShards.at(shardIndex)) {
        return;
    }

    // a sealed record goes through the chain
    const LedgerDefinitions::LedgerMessageType ledgerMessageType
        = LedgerDefinitions::toLedgerMessageType(envelope.getMessageType());
    const std::vector<uint8_t> &body = envelope.getBody();
    if (ledgerMessageType == LedgerDefinitions::LedgerMessageType::AUDIT_RECORD) {
        const LedgerMessages::AuditRecord auditRecord(body.data(), body.size());
        if (!auditRecord.getValid()) {
            // warn the user
            const std::string warningMessage = "Audit follower dropped a record of "
                                               + getShardName(shardIndex) + " that does not decode";
            Utils::logWarning(warningMessage);

            // do not proceed further
            return;
        }
        this->handleRecord(shardIndex, auditRecord, false);
    }

    // the head tells a lost tail, and a head that the chain disagrees with is a broken chain
    else if (ledgerMessageType == LedgerDefinitions::LedgerMessageType::AUDIT_HEAD) {
        const LedgerMessages::AuditHead auditHead(body.data(), body.size());
        if (!auditHead.getValid() || auditHead.getShardName() != getShardName(shardIndex)) {
            return;
        }
        const AuditChain::AuditChain &auditChain = *this->auditChains.at(shardIndex);
        if (auditHead.getHeadSequence() > auditChain.getHeadSequence()) {
            this->rangeWanted.at(shardIndex) = true;
            this->requestRange(shardIndex);
        } else if (auditHead.getHeadSequence() == auditChain.getHeadSequence()
                   && !Crypto::getEqual(auditHead.getHeadHash(), auditChain.getHeadHash())) {
            this->breakChain(shardIndex, "the audit head differs from the stored chain");
        }
    }
}

void AuditFollower::onReceivedGap(const std::string &topic,
                                  [[maybe_unused]] const uint64_t firstMissing,
                                  [[maybe_unused]] const uint64_t lastMissing)
{
    // topic must be the feed of a shard that is followed and not broken
    size_t shardIndex = 0;
    if (!getShardIndexWithTopic(topic, this->auditChains.size(), shardIndex)
        || this->brokenShards.at(shardIndex)) {
        return;
    }

    // publications were lost, the outbox has the records
    this->rangeWanted.at(shardIndex) = true;
    this->requestRange(shardIndex);
}

uint64_t AuditFollower::getHeadSequence(const size_t shardIndex) const
{
    // shard must be followed
    if (shardIndex >= this->headSequences.size()) {
        return 0;
    }

    // expose the head
    return this->headSequences.at(shardIndex);
}

uint64_t AuditFollower::getStoredCount() const
{
    // expose the count
    return this->storedCount;
}

uint64_t AuditFollower::getFilledCount() const
{
    // expose the count
    return this->filledCount;
}

uint64_t AuditFollower::getBrokenCount() const
{
    // expose the count
    return this->brokenCount;
}

bool AuditFollower::openSockets(Reactor::Reactor &reactor)
{
    // every shard needs a feed and the endpoints of its requests
    const size_t shardCount = this->auditFollowerOptions.followEndpoints.size();
    if (shardCount == 0 || this->auditFollowerOptions.serverEndpoints.size() != shardCount
        || std::any_of(this->auditFollowerOptions.serverEndpoints.cbegin(),
                       this->auditFollowerOptions.serverEndpoints.cend(),
                       [](const std::vector<std::string> &endpoints) {
                           return endpoints.empty();
                       })) {
        // warn the user
        Utils::logWarning("Audit follower needs a feed and a request endpoint for every shard");

        // do not proceed further
        return false;
    }

    // a secured follower is a CURVE client with its key pair and the public key of the servers
    SocketOptions::SocketOptions socketOptions;
    if (this->auditFollowerOptions.secured) {
        const KeyStore::KeyStore keyStore(this->auditFollowerOptions.keyDirectory);
        CurveKeyPair::CurveKeyPair curveKeyPair;
        std::string serverPublicKey;
        const CurveKeys::KeyStatusType keyPairStatusType
            = keyStore.loadKeyPair(this->auditFollowerOptions.keyName, curveKeyPair);
        const CurveKeys::KeyStatusType serverKeyStatusType
            = keyStore.loadPublicKey(this->auditFollowerOptions.serverKeyName, serverPublicKey);
        if (keyPairStatusType != CurveKeys::KeyStatusType::VALID
            || serverKeyStatusType != CurveKeys::KeyStatusType::VALID) {
            // warn the user
            const std::string warningMessage
                = "Audit follower can not load its keys from "
                  + this->auditFollowerOptions.keyDirectory + ": key pair "
                  + this->auditFollowerOptions.keyName + " "
                  + std::string(CurveKeys::fromKeyStatusType(keyPairStatusType)) + ", server key "
                  + this->auditFollowerOptions.serverKeyName + " "
                  + std::string(CurveKeys::fromKeyStatusType(serverKeyStatusType));
            Utils::logWarning(warningMessage);

            // do not proceed further
            return false;
        }
        socketOptions.mechanismType = Definitions::MechanismType::CURVE;
        socketOptions.curvePublicKey = curveKeyPair.publicKey;
        socketOptions.curveSecretKey = curveKeyPair.secretKey;
        socketOptions.curveServerKey = serverPublicKey;
        std::fill(curveKeyPair.secretKey.begin(), curveKeyPair.secretKey.end(), '\0');
    }

    // the chains start empty, the stored records move them to their heads
    this->auditChains.clear();
    this->waitingRecords.clear();
    this->brokenShards.assign(shardCount, false);
    this->rangeWanted.assign(shardCount, true);
    this->rangePending.assign(shardCount, false);
    this->storeFailed = false;
    this->storeFailedTime = std::chrono::milliseconds::zero();
    this->storedCount = 0;
    this->filledCount = 0;
    this->brokenCount = 0;
    size_t shardIndex = 0;
    while (shardIndex < shardCount) {
        this->auditChains.push_back(std::unique_ptr<AuditChain::AuditChain>(
            new AuditChain::AuditChain(getShardName(shardIndex))));
        this->waitingRecords.push_back(std::map<uint64_t, LedgerMessages::AuditRecord>());
        this->headSequences.at(shardIndex) = 0;
        ++shardIndex;
    }

    // read and verify the store, a record that does not chain stops its shard
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    if (!MessageJournal::readJournalRecords(this->auditFollowerOptions.storePath,
                                            journalRecords,
                                            skippedByteCount)) {
        // a store that does not exist yet is an empty one
        journalRecords.clear();
    }
    size_t foreignCount = 0;
    std::for_each(journalRecords.cbegin(),
                  journalRecords.cend(),
                  [this, &foreignCount](const MessageJournal::JournalRecord &journalRecord) {
                      if (LedgerDefinitions::toLedgerRecordType(journalRecord.recordType)
                          != LedgerDefinitions::LedgerRecordType::AUDIT_RECORD) {
                          return;
                      }
                      const LedgerMessages::AuditRecord auditRecord(journalRecord.payload.data(),
                                                                    journalRecord.payload.size());
                      const std::vector<uint8_t> &entryBytes = auditRecord.getEntryBytes();
                      const LedgerMessages::AuditEntry auditEntry(entryBytes.data(),
                                                                  entryBytes.size());
                      size_t entryShardIndex = 0;
                      const bool known
                          = auditRecord.getValid() && auditEntry.getValid()
                            && getShardIndexWithTopic(std::string(
                                                          LedgerDefinitions::AUDIT_TOPIC_PREFIX)
                                                          + auditEntry.getShardName(),
                                                      this->auditChains.size(),
                                                      entryShardIndex);
                      if (!known) {
                          ++foreignCount;
                          return;
                      }
                      if (this->brokenShards.at(entryShardIndex)) {
                          return;
                      }

                      // a copy of the head comes from a failed write and a range fetch, an older record breaks
                      AuditChain::AuditChain &auditChain = *this->auditChains.at(entryShardIndex);
                      const AuditChain::ChainStatusType chainStatusType = auditChain.verify(
                          auditRecord);
                      if (chainStatusType == AuditChain::ChainStatusType::DUPLICATE
                          && getRecordSequence(auditRecord) == auditChain.getHeadSequence()) {
                          return;
                      }
                      if (chainStatusType != AuditChain::ChainStatusType::VALID) {
                          this->breakChain(entryShardIndex, "the audit store does not chain");
                          return;
                      }
                      this->headSequences.at(entryShardIndex) = auditChain.getHeadSequence();
                  });
    if (foreignCount != 0) {
        // warn the user
        const std::string warningMessage = "Audit store holds " + std::to_string(foreignCount)
                                           + " records of no followed shard, they are kept";
        Utils::logWarning(warningMessage);
    }
    this->storedCount
        = std::accumulate(this->auditChains.cbegin(),
                          this->auditChains.cend(),
                          static_cast<uint64_t>(0),
                          [](const uint64_t count,
                             const std::unique_ptr<AuditChain::AuditChain> &auditChain) {
                              return count + auditChain->getHeadSequence();
                          });

    // the store takes the verified records, every one is flushed before it counts
    this->auditStore.reset(
        new MessageJournal::MessageJournal(this->auditFollowerOptions.storePath, true));
    if (!this->auditStore->open()) {
        // warn the user
        const std::string warningMessage = "Audit follower can not open its store "
                                           + this->auditFollowerOptions.storePath;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // one subscriber of the feed and one range client for every shard
    this->subscribers.clear();
    this->rangeCollectors.clear();
    this->rangeClients.clear();
    this->socketShardIndexes.clear();
    this->rangeSockets.clear();
    shardIndex = 0;
    while (shardIndex < shardCount) {
        this->subscribers.push_back(std::unique_ptr<Subscriber::Subscriber>(
            new Subscriber::Subscriber(this->getContext(),
                                       *this,
                                       "audit-follower-feed-" + std::to_string(shardIndex),
                                       false)));
        if (this->subscribers.back()->open(this->auditFollowerOptions.followEndpoints.at(shardIndex),
                                           socketOptions)
                != Definitions::SocketStatusType::CONNECTED
            || this->subscribers.back()->subscribe(
                   std::string(LedgerDefinitions::AUDIT_TOPIC_PREFIX))
                   != Definitions::SocketStatusType::OPENED) {
            // warn the user
            const std::string warningMessage = "Audit follower can not follow "
                                               + this->auditFollowerOptions.followEndpoints.at(
                                                   shardIndex);
            Utils::logWarning(warningMessage);

            // do not proceed further
            return false;
        }
        const size_t feedIndex = reactor.addSocket(this->subscribers.back()->getSocket());
        this->socketShardIndexes.resize(std::max(this->socketShardIndexes.size(), feedIndex + 1));
        this->rangeSockets.resize(this->socketShardIndexes.size(), false);
        this->socketShardIndexes.at(feedIndex) = shardIndex;

        // the range client asks the servers of the shard for the missing records
        this->rangeCollectors.push_back(std::unique_ptr<ResponseCollector::ResponseCollector>(
            new ResponseCollector::ResponseCollector()));
        this->rangeClients.push_back(std::unique_ptr<RequestClient::RequestClient>(
            new RequestClient::RequestClient(this->getContext(),
                                             this->getClock(),
                                             *this->rangeCollectors.back(),
                                             "audit-follower-range-" + std::to_string(shardIndex),
                                             this->auditFollowerOptions.serverEndpoints.at(
                                                 shardIndex),
                                             this->auditFollowerOptions.seed
                                                 + static_cast<uint32_t>(shardIndex))));
        if (this->rangeClients.back()->open(socketOptions)
            != Definitions::SocketStatusType::CONNECTED) {
            // warn the user
            const std::string warningMessage = "Audit follower can not connect its range client of "
                                               + getShardName(shardIndex);
            Utils::logWarning(warningMessage);

            // do not proceed further
            return false;
        }
        const size_t rangeIndex = reactor.addSocket(this->rangeClients.back()->getSocket());
        this->socketShardIndexes.resize(std::max(this->socketShardIndexes.size(), rangeIndex + 1));
        this->rangeSockets.resize(this->socketShardIndexes.size(), false);
        this->socketShardIndexes.at(rangeIndex) = shardIndex;
        this->rangeSockets.at(rangeIndex) = true;
        ++shardIndex;
    }

    // notify the user
    const std::string debugMessage = "Audit follower follows " + std::to_string(shardCount)
                                     + " shards from " + std::to_string(this->storedCount)
                                     + " stored records";
    Utils::logDebug(debugMessage);

    // sockets opened successfully
    return true;
}

void AuditFollower::closeSockets()
{
    // close the sockets in the thread that owns them
    std::for_each(this->subscribers.begin(),
                  this->subscribers.end(),
                  [](std::unique_ptr<Subscriber::Subscriber> &subscriber) { subscriber->close(); });
    std::for_each(this->rangeClients.begin(),
                  this->rangeClients.end(),
                  [](std::unique_ptr<RequestClient::RequestClient> &rangeClient) {
                      rangeClient->close();
                  });
    this->subscribers.clear();
    this->rangeClients.clear();
    this->rangeCollectors.clear();

    // close the store
    if (this->auditStore != nullptr) {
        this->auditStore->close();
    }
    this->auditStore.reset(nullptr);
}

void AuditFollower::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // message must come from a socket of a shard
    if (socketIndex >= this->socketShardIndexes.size()) {
        return;
    }
    const size_t shardIndex = this->socketShardIndexes.at(socketIndex);

    // a response of the range client
    if (this->rangeSockets.at(socketIndex)) {
        [[maybe_unused]] const Definitions::MessageStatusType responseStatusType
            = this->rangeClients.at(shardIndex)->onReceivedMessage(frames);
        this->collectRangeResults(shardIndex);
        this->requestRange(shardIndex);
        return;
    }

    // a publication of the feed
    const Definitions::MessageStatusType publicationStatusType = this->subscribers.at(shardIndex)
                                                                     ->onReceivedMessage(frames);
    if (publicationStatusType != Definitions::MessageStatusType::DECODED) {
        // warn the user
        const std::string warningMessage = "Audit follower dropped a publication of "
                                           + getShardName(shardIndex) + ": "
                                           + std::string(Definitions::getMessageStatusTypeText(
                                               publicationStatusType));
        Utils::logWarning(warningMessage);
    }
}

void AuditFollower::maintain(const std::chrono::milliseconds currentTime)
{
    // a store that failed opens again after a pause, then every shard asks for what it dropped
    if (this->storeFailed
        && currentTime - this->storeFailedTime >= LedgerSettings::AUDIT_HEAD_PERIOD_MSEC) {
        this->storeFailedTime = currentTime;
        if (this->auditStore->open()) {
            this->storeFailed = false;
            this->rangeWanted.assign(this->rangeWanted.size(), true);
            Utils::logDebug("Audit follower opened its store again");
        }
    }

    // the range clients retry their requests, then the results and the next requests follow
    size_t shardIndex = 0;
    while (shardIndex < this->rangeClients.size()) {
        this->rangeClients.at(shardIndex)->maintain(currentTime);
        this->collectRangeResults(shardIndex);
        this->requestRange(shardIndex);
        ++shardIndex;
    }
}

AuditChain::ChainStatusType AuditFollower::acceptRecord(
    const size_t shardIndex, const LedgerMessages::AuditRecord &auditRecord, const bool fromRange)
{
    // verify the record, a valid one moves the chain on
    AuditChain::AuditChain &auditChain = *this->auditChains.at(shardIndex);
    const uint64_t previousSequence = auditChain.getHeadSequence();
    const std::vector<uint8_t> previousHash = auditChain.getHeadHash();
    const AuditChain::ChainStatusType chainStatusType = auditChain.verify(auditRecord);
    if (chainStatusType != AuditChain::ChainStatusType::VALID) {
        return chainStatusType;
    }

    // the store must have the record on the disk before it counts
    if (!this->auditStore->append(LedgerDefinitions::fromLedgerRecordType(
                                      LedgerDefinitions::LedgerRecordType::AUDIT_RECORD),
                                  this->getClock().getWallTime(),
                                  auditRecord.getBytes())
        || !this->auditStore->flush()) {
        // warn the user
        const std::string warningMessage = "Audit follower can not store record "
                                           + std::to_string(previousSequence + 1) + " of "
                                           + getShardName(shardIndex)
                                           + ", the store opens again after a head period";
        Utils::logWarning(warningMessage);

        // the record is not part of the chain until it is stored, a range request fetches it again
        auditChain.reset(previousSequence, previousHash);
        this->auditStore->close();
        this->storeFailed = true;
        this->storeFailedTime = this->getClock().getTime();
        return AuditChain::ChainStatusType::UNKNOWN;
    }

    // keep track of the stored record
    this->headSequences.at(shardIndex) = auditChain.getHeadSequence();
    ++this->storedCount;
    if (fromRange) {
        ++this->filledCount;
    }

    // record stored successfully
    return chainStatusType;
}

void AuditFollower::handleRecord(const size_t shardIndex,
                                 const LedgerMessages::AuditRecord &auditRecord,
                                 const bool fromRange)
{
    // a broken shard is not followed any more, and no record is taken while the store is down
    if (this->brokenShards.at(shardIndex) || this->storeFailed) {
        return;
    }
    const AuditChain::ChainStatusType chainStatusType = this->acceptRecord(shardIndex,
                                                                           auditRecord,
                                                                           fromRange);

    // a record that follows the head was stored, the waiting records may follow it now
    if (chainStatusType == AuditChain::ChainStatusType::VALID) {
        this->drainWaitingRecords(shardIndex);
    }

    // a record after a gap waits for the range request, too many of them are dropped and fetched again
    else if (chainStatusType == AuditChain::ChainStatusType::GAP) {
        std::map<uint64_t, LedgerMessages::AuditRecord> &waiting = this->waitingRecords.at(
            shardIndex);
        waiting.insert(std::make_pair(getRecordSequence(auditRecord), auditRecord));
        if (waiting.size() > LedgerSettings::MAXIMUM_BUFFERED_AUDIT_RECORD_COUNT) {
            waiting.clear();
        }
        this->rangeWanted.at(shardIndex) = true;
        this->requestRange(shardIndex);
    }

    // a record that does not chain breaks the shard, it is never stored
    else if (chainStatusType == AuditChain::ChainStatusType::BROKEN_HASH) {
        this->breakChain(shardIndex, "a record does not chain to the head");
    }

    // a record of another shard or one that does not decode is dropped
    else if (chainStatusType == AuditChain::ChainStatusType::MALFORMED
             || chainStatusType == AuditChain::ChainStatusType::WRONG_SHARD) {
        // warn the user
        const std::string warningMessage = "Audit follower dropped a record of "
                                           + getShardName(shardIndex) + ": "
                                           + std::string(
                                               AuditChain::fromChainStatusType(chainStatusType));
        Utils::logWarning(warningMessage);
    }
}

void AuditFollower::drainWaitingRecords(const size_t shardIndex)
{
    // store the waiting records in their order while they follow the head
    std::map<uint64_t, LedgerMessages::AuditRecord> &waiting = this->waitingRecords.at(shardIndex);
    const AuditChain::AuditChain &auditChain = *this->auditChains.at(shardIndex);
    while (!waiting.empty() && !this->brokenShards.at(shardIndex) && !this->storeFailed) {
        const std::map<uint64_t, LedgerMessages::AuditRecord>::iterator iterator = waiting.begin();
        if (iterator->first > auditChain.getHeadSequence() + 1) {
            break;
        }
        const LedgerMessages::AuditRecord auditRecord = iterator->second;
        waiting.erase(iterator);
        if (this->acceptRecord(shardIndex, auditRecord, false)
            == AuditChain::ChainStatusType::BROKEN_HASH) {
            this->breakChain(shardIndex, "a waiting record does not chain to the head");
        }
    }
}

void AuditFollower::breakChain(const size_t shardIndex, const std::string &reason)
{
    // a shard breaks once
    if (this->brokenShards.at(shardIndex)) {
        return;
    }

    // keep track of the broken chain and stop following the shard
    this->brokenShards.at(shardIndex) = true;
    this->waitingRecords.at(shardIndex).clear();
    ++this->brokenCount;

    // warn the user
    const std::string warningMessage = "Audit chain of " + getShardName(shardIndex)
                                       + " is broken after record "
                                       + std::to_string(
                                           this->auditChains.at(shardIndex)->getHeadSequence())
                                       + ": " + reason + ", the shard is not followed any more";
    Utils::logWarning(warningMessage);
}

void AuditFollower::requestRange(const size_t shardIndex)
{
    // a request is sent when one is wanted, none is in flight and the store takes records
    if (shardIndex >= this->rangeClients.size() || this->brokenShards.at(shardIndex)
        || !this->rangeWanted.at(shardIndex) || this->rangePending.at(shardIndex)
        || this->storeFailed) {
        return;
    }

    // ask for the records after the head, the server cuts the range to its limit
    const uint64_t firstSequence = this->auditChains.at(shardIndex)->getHeadSequence() + 1;
    const LedgerMessages::AuditRangeRequest
        auditRangeRequest(firstSequence,
                          firstSequence + LedgerSettings::MAXIMUM_AUDIT_RANGE_COUNT - 1);
    uint64_t requestId = 0;
    if (this->rangeClients.at(shardIndex)
            ->sendRequest(LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST),
                          auditRangeRequest.getBytes(),
                          requestId)
        == Definitions::RequestStatusType::REJECTED) {
        return;
    }

    // keep track of the request in flight
    this->rangeWanted.at(shardIndex) = false;
    this->rangePending.at(shardIndex) = true;
}

void AuditFollower::collectRangeResults(const size_t shardIndex)
{
    // handle the responses, the records of a range are verified like the ones of the feed
    std::vector<ResponseCollector::ReceivedResponse> receivedResponses;
    this->rangeCollectors.at(shardIndex)->takeResponses(receivedResponses);
    std::for_each(
        receivedResponses.cbegin(),
        receivedResponses.cend(),
        [this, shardIndex](const ResponseCollector::ReceivedResponse &receivedResponse) {
            this->rangePending.at(shardIndex) = false;
            const LedgerMessages::AuditRangeResponse
                auditRangeResponse(receivedResponse.body.data(), receivedResponse.body.size());
            if (receivedResponse.messageType
                    != LedgerDefinitions::fromLedgerMessageType(
                        LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE)
                || !auditRangeResponse.getValid()
                || auditRangeResponse.getLedgerStatusType()
                       != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
                // warn the user, the next head or gap asks again
                const std::string warningMessage = "Audit follower got no range of "
                                                   + getShardName(shardIndex)
                                                   + ", the server refused or answered badly";
                Utils::logWarning(warningMessage);
                return;
            }

            // store the records and ask again when the chain progressed and the shard has more
            const uint64_t previousSequence = this->auditChains.at(shardIndex)->getHeadSequence();
            const std::vector<LedgerMessages::AuditRecord> &auditRecords = auditRangeResponse
                                                                               .getAuditRecords();
            std::for_each(auditRecords.cbegin(),
                          auditRecords.cend(),
                          [this, shardIndex](const LedgerMessages::AuditRecord &auditRecord) {
                              this->handleRecord(shardIndex, auditRecord, true);
                          });
            const uint64_t headSequence = this->auditChains.at(shardIndex)->getHeadSequence();
            if (headSequence > previousSequence
                && auditRangeResponse.getHeadSequence() > headSequence) {
                this->rangeWanted.at(shardIndex) = true;
            }
        });

    // a request without an answer after its retries is reported, the next head or gap asks again
    std::vector<RetryReport::RetryReport> retryReports;
    this->rangeCollectors.at(shardIndex)->takeRetryReports(retryReports);
    std::for_each(retryReports.cbegin(),
                  retryReports.cend(),
                  [this, shardIndex](const RetryReport::RetryReport &retryReport) {
                      this->rangePending.at(shardIndex) = false;
                      const std::string warningMessage
                          = "Audit follower got no answer to its range request of "
                            + getShardName(shardIndex) + ": "
                            + RetryReport::getRetryReportText(retryReport);
                      Utils::logWarning(warningMessage);
                  });
}

} // namespace netcom::AuditFollower
