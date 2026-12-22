#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/ledger/include/AccountBook.h"
#include "../apps/ledger/include/AuditChain.h"
#include "../apps/ledger/include/AuditFollower.h"
#include "../apps/ledger/include/LedgerDatabase.h"
#include "../apps/ledger/include/LedgerDefinitions.h"
#include "../apps/ledger/include/LedgerMessages.h"
#include "../apps/ledger/include/LedgerServer.h"
#include "../apps/ledger/include/LedgerSettings.h"
#include "../apps/ledger/include/Money.h"
#include "../core/include/Definitions.h"
#include "../core/include/HostClock.h"
#include "../message/include/Envelope.h"
#include "../message/include/MessageJournal.h"
#include "../patterns/include/Publisher.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestAuditFollower
{
public:
    /*
     * Audit follower test fixture, a shard database with a server for the range requests.
     */
    TestAuditFollower()
        : databasePath("netcom_test_audit_follower.db")
        , storePath("netcom_test_audit_follower.journal")
        , hostClock()
        , serverContext()
        , followerContext(new Context::Context())
        , writer()
        , keyNumber(1)
        , ledgerServer()
        , follower()
        , feed()
    {
        // start without files of an earlier run
        this->removeFiles();
    }
    ~TestAuditFollower()
    {
        // the threads end before the files and the contexts go
        this->follower.reset(nullptr);
        this->feed.reset(nullptr);
        this->ledgerServer.reset(nullptr);
        this->writer.reset(nullptr);
        this->removeFiles();
    }

    /*
     * Remove the files of the fixture, with the WAL and shared memory files of the database.
     */
    void removeFiles() const
    {
        // a file that does not exist is not an error here
        const std::vector<std::string> paths({this->databasePath,
                                              this->databasePath + "-wal",
                                              this->databasePath + "-shm",
                                              this->storePath});
        std::for_each(paths.cbegin(), paths.cend(), [](const std::string &path) {
            [[maybe_unused]] const int result = std::remove(path.c_str());
        });
    }

    /*
     * Get the request key of a number.
     */
    [[nodiscard]] static std::vector<uint8_t> getKey(const uint64_t number)
    {
        // 16 bytes with the number at the end
        std::vector<uint8_t> key(LedgerDefinitions::REQUEST_KEY_SIZE, 0);
        for (size_t index = 0; index < sizeof(number); ++index) {
            key.at(key.size() - 1 - index) = static_cast<uint8_t>(number >> (8 * index));
        }
        return key;
    }

    /*
     * Run one operation in one transaction of the writer.
     */
    void post(const std::vector<std::string> &accountNames,
              const std::function<LedgerDefinitions::LedgerStatusType(
                  AccountBook::AccountBook &, AccountBook::BookEntry &)> &operation)
    {
        // take the write lock first, then read the accounts
        REQUIRE(this->writer->beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        std::vector<std::string> names = accountNames;
        names.push_back(AccountBook::getExternalAccountName("EUR"));
        names.push_back(AccountBook::getClearingAccountName("EUR"));
        AccountBook::AccountBook accountBook;
        REQUIRE(this->writer->loadAccounts(names, accountBook)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        AccountBook::BookEntry bookEntry;
        REQUIRE(operation(accountBook, bookEntry) == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        uint64_t entryId = 0;
        REQUIRE(this->writer->storeEntry(bookEntry,
                                         accountBook,
                                         TEXT_SCOPE,
                                         getKey(this->keyNumber),
                                         TEXT_OWNER,
                                         std::chrono::milliseconds(
                                             1000 + static_cast<int64_t>(this->keyNumber)),
                                         entryId)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        ++this->keyNumber;
        REQUIRE(this->writer->commitTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    }

    /*
     * Create the shard database with two accounts, the records 1 and 2, then post transfers up to a record count.
     */
    void fillShard(const uint64_t recordCount)
    {
        // the first call creates the file and opens the accounts
        if (!this->writer) {
            this->writer.reset(
                new LedgerDatabase::LedgerDatabase(this->databasePath,
                                                   TEXT_SHARD_0,
                                                   LedgerDefinitions::SynchronousType::NORMAL,
                                                   0));
            REQUIRE(this->writer->open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
            this->post(std::vector<std::string>({"alice"}),
                       [](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                           return accountBook.openAccount("alice",
                                                          TEXT_OWNER,
                                                          Money::Money(100000000, "EUR"),
                                                          bookEntry);
                       });
            this->post(std::vector<std::string>({"bob"}),
                       [](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                           return accountBook.openAccount("bob",
                                                          TEXT_OWNER,
                                                          Money::Money(0, "EUR"),
                                                          bookEntry);
                       });
        }
        while (this->getHeadSequence() < recordCount) {
            this->post(std::vector<std::string>({"alice", "bob"}),
                       [](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                           return accountBook.transfer("alice",
                                                       TEXT_BOB,
                                                       Money::Money(10, "EUR"),
                                                       bookEntry);
                       });
        }
    }

    /*
     * Get the sequence of the head of the outbox.
     */
    [[nodiscard]] uint64_t getHeadSequence() const
    {
        // read the head
        uint64_t headSequence = 0;
        std::vector<uint8_t> headHash;
        REQUIRE(this->writer->getAuditHead(headSequence, headHash)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        return headSequence;
    }

    /*
     * Get the records of the outbox from a first sequence on.
     */
    [[nodiscard]] std::vector<LedgerMessages::AuditRecord> getRecords(
        const uint64_t firstSequence) const
    {
        // read the whole outbox
        std::vector<LedgerMessages::AuditRecord> auditRecords;
        REQUIRE(this->writer->getAuditRecords(firstSequence, 100000, auditRecords)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        return auditRecords;
    }

    /*
     * Start the server of the shard, it serves the range requests and has its own feed.
     */
    void startServer()
    {
        // an insecure server of one shard
        this->serverContext.reset(new Context::Context());
        LedgerServer::LedgerServerOptions ledgerServerOptions;
        ledgerServerOptions.endpoint = TestSupport::getWildcardEndpoint();
        ledgerServerOptions.auditEndpoint = TestSupport::getWildcardEndpoint();
        ledgerServerOptions.databasePath = this->databasePath;
        ledgerServerOptions.shardIndex = 0;
        ledgerServerOptions.shardCount = 1;
        ledgerServerOptions.secured = false;
        this->ledgerServer.reset(new LedgerServer::LedgerServer(*this->serverContext,
                                                                this->hostClock,
                                                                ledgerServerOptions));
        REQUIRE(this->ledgerServer->open());
    }

    /*
     * Open a feed that the test controls, a publisher that the follower subscribes to.
     */
    void startFeed()
    {
        // the follower connects to the bound endpoint
        this->feed.reset(new Publisher::Publisher(*this->followerContext,
                                                  this->hostClock,
                                                  TEXT_TEST_FEED,
                                                  Definitions::SocketType::XPUB,
                                                  false));
        REQUIRE(this->feed->open(TestSupport::getWildcardEndpoint())
                == Definitions::SocketStatusType::BOUND);
    }

    /*
     * Get the options of a follower of the shard, on the feed of the server or of the test.
     */
    [[nodiscard]] AuditFollower::AuditFollowerOptions getOptions(const bool ownFeed) const
    {
        // the range requests always go to the server
        AuditFollower::AuditFollowerOptions auditFollowerOptions;
        auditFollowerOptions.followEndpoints = std::vector<std::string>(
            {ownFeed ? this->feed->getEndpoint() : this->ledgerServer->getAuditEndpoint()});
        auditFollowerOptions.serverEndpoints = std::vector<std::vector<std::string>>(
            {std::vector<std::string>({this->ledgerServer->getEndpoint()})});
        auditFollowerOptions.storePath = this->storePath;
        auditFollowerOptions.secured = false;
        return auditFollowerOptions;
    }

    /*
     * Start the follower of the fixture.
     */
    void startFollower(const AuditFollower::AuditFollowerOptions &auditFollowerOptions)
    {
        // the follower runs its own thread
        this->follower.reset(new AuditFollower::AuditFollower(*this->followerContext,
                                                              this->hostClock,
                                                              auditFollowerOptions));
        REQUIRE(this->follower->start());
    }

    /*
     * Wait until the follower stored up to a sequence.
     */
    [[nodiscard]] bool waitForHead(const uint64_t headSequence) const
    {
        // the head is an atomic that the worker thread sets
        return TestSupport::waitFor(
            [this, headSequence]() { return this->follower->getHeadSequence(0) >= headSequence; });
    }

    /*
     * Wait until the XPUB feed of the test counted the subscription of the follower.
     */
    [[nodiscard]] bool waitForSubscription() const
    {
        // hand the subscription messages to the publisher
        return TestSupport::waitFor([this]() {
            std::vector<zmq::message_t> frames;
            while (this->feed->getSocket().receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                this->feed->onReceivedMessage(frames);
            }
            return this->feed->getSubscriptionCount() >= 1;
        });
    }

    /*
     * Publish one record on the feed of the test.
     */
    void publishRecord(const LedgerMessages::AuditRecord &auditRecord) const
    {
        // the topic of the shard
        REQUIRE(this->feed->publish("audit/shard-0",
                                    LedgerDefinitions::fromLedgerMessageType(
                                        LedgerDefinitions::LedgerMessageType::AUDIT_RECORD),
                                    auditRecord.getBytes())
                == Definitions::SocketStatusType::SENT);
    }

    /*
     * Publish a head on the feed of the test.
     */
    void publishHead(const uint64_t headSequence, const std::vector<uint8_t> &headHash) const
    {
        // the topic of the shard
        const LedgerMessages::AuditHead auditHead("shard-0", headSequence, headHash);
        REQUIRE(this->feed->publish("audit/shard-0",
                                    LedgerDefinitions::fromLedgerMessageType(
                                        LedgerDefinitions::LedgerMessageType::AUDIT_HEAD),
                                    auditHead.getBytes())
                == Definitions::SocketStatusType::SENT);
    }

    /*
     * Get the records of the store with their payloads decoded, and verify them with a new chain.
     */
    [[nodiscard]] bool readStore(std::vector<LedgerMessages::AuditRecord> &auditRecords) const
    {
        // every record is an audit record and chains to the one before
        std::vector<MessageJournal::JournalRecord> journalRecords;
        size_t skippedByteCount = 0;
        if (!MessageJournal::readJournalRecords(this->storePath, journalRecords, skippedByteCount)) {
            return false;
        }
        AuditChain::AuditChain auditChain("shard-0");
        size_t index = 0;
        while (index < journalRecords.size()) {
            const MessageJournal::JournalRecord &journalRecord = journalRecords.at(index);
            const LedgerMessages::AuditRecord auditRecord(journalRecord.payload.data(),
                                                          journalRecord.payload.size());
            if (journalRecord.recordType
                    != LedgerDefinitions::fromLedgerRecordType(
                        LedgerDefinitions::LedgerRecordType::AUDIT_RECORD)
                || auditChain.verify(auditRecord) != AuditChain::ChainStatusType::VALID) {
                return false;
            }
            auditRecords.push_back(auditRecord);
            ++index;
        }
        return skippedByteCount == 0;
    }

    /*
     * Write records into the store the way the follower does.
     */
    void writeStore(const std::vector<LedgerMessages::AuditRecord> &auditRecords) const
    {
        // append every record with the record type of the store
        MessageJournal::MessageJournal journal(this->storePath, true);
        REQUIRE(journal.open());
        std::for_each(auditRecords.cbegin(),
                      auditRecords.cend(),
                      [&journal](const LedgerMessages::AuditRecord &auditRecord) {
                          REQUIRE(
                              journal.append(LedgerDefinitions::fromLedgerRecordType(
                                                 LedgerDefinitions::LedgerRecordType::AUDIT_RECORD),
                                             1000ms,
                                             auditRecord.getBytes()));
                      });
        journal.close();
    }

    /*
     * Get the same record with the hash changed in one byte.
     */
    [[nodiscard]] static LedgerMessages::AuditRecord getForgedRecord(
        const LedgerMessages::AuditRecord &auditRecord)
    {
        // the entry is real, the hash is not the one of the chain
        std::vector<uint8_t> forgedHash = auditRecord.getRecordHash();
        forgedHash.at(0) = static_cast<uint8_t>(forgedHash.at(0) ^ 0x01);
        return LedgerMessages::AuditRecord(auditRecord.getEntryBytes(), forgedHash);
    }

    // delete copy and move operators
    TestAuditFollower(const TestAuditFollower &other) = delete;
    TestAuditFollower &operator=(const TestAuditFollower &other) = delete;
    TestAuditFollower(TestAuditFollower &&other) noexcept = delete;
    TestAuditFollower &operator=(TestAuditFollower &&other) noexcept = delete;

protected:
    static inline const std::string TEXT_BOB = "bob";     // text that the lines of the tests use
    static inline const std::string TEXT_OWNER = "owner"; // text that the lines of the tests use
    static inline const std::string TEXT_SCOPE = "scope"; // text that the lines of the tests use
    static inline const std::string TEXT_SHARD_0 = "shard-0"; // text that the lines of the tests use

    static inline const std::string TEXT_TEST_FEED
        = "test-feed"; // text that the lines of the tests use

    const std::string databasePath;                    // database file of the shard
    const std::string storePath;                       // audit store of the follower
    HostClock::HostClock hostClock;                    // real clock
    std::unique_ptr<Context::Context> serverContext;   // context of the server
    std::unique_ptr<Context::Context> followerContext; // context of the follower and the test feed
    std::unique_ptr<LedgerDatabase::LedgerDatabase> writer;   // writer connection of the test
    uint64_t keyNumber;                                       // number of the next request key
    std::unique_ptr<LedgerServer::LedgerServer> ledgerServer; // server of the shard
    std::unique_ptr<AuditFollower::AuditFollower> follower;   // follower under test
    std::unique_ptr<Publisher::Publisher> feed;               // feed that the test controls
};

TEST_CASE_METHOD(TestAuditFollower,
                 "The follower catches up through range requests and then follows the feed",
                 "[AuditFollower][testCatchUpAndLive]")
{
    // the shard has 10 records, its feed starts at the head
    fillShard(10);
    startServer();
    startFollower(getOptions(false));
    REQUIRE(waitForHead(10));
    REQUIRE(follower->getStoredCount() == static_cast<uint64_t>(10));
    REQUIRE(follower->getFilledCount() == static_cast<uint64_t>(10));
    REQUIRE(follower->getBrokenCount() == static_cast<uint64_t>(0));

    // new records come through the feed without a range request
    fillShard(15);
    REQUIRE(waitForHead(15));
    REQUIRE(follower->getStoredCount() == static_cast<uint64_t>(15));

    // the store holds the same chain as the outbox
    follower->stop();
    std::vector<LedgerMessages::AuditRecord> storedRecords;
    REQUIRE(readStore(storedRecords));
    const std::vector<LedgerMessages::AuditRecord> outboxRecords = getRecords(1);
    REQUIRE(storedRecords.size() == outboxRecords.size());
    size_t index = 0;
    while (index < storedRecords.size()) {
        // raw bytes break the reporter, so the hashes are compared as a flag
        const bool sameHash = storedRecords.at(index).getRecordHash()
                              == outboxRecords.at(index).getRecordHash();
        REQUIRE(sameHash);
        ++index;
    }
}

TEST_CASE_METHOD(TestAuditFollower,
                 "The follower reads more records than one range response holds",
                 "[AuditFollower][testRangePages]")
{
    // two pages and a part
    const uint64_t recordCount = 2 * LedgerSettings::MAXIMUM_AUDIT_RANGE_COUNT + 6;
    fillShard(recordCount);
    startServer();
    startFollower(getOptions(false));
    REQUIRE(waitForHead(recordCount));
    REQUIRE(follower->getStoredCount() == recordCount);
    REQUIRE(follower->getFilledCount() == recordCount);
    follower->stop();
    std::vector<LedgerMessages::AuditRecord> storedRecords;
    REQUIRE(readStore(storedRecords));
    REQUIRE(storedRecords.size() == static_cast<size_t>(recordCount));
}

TEST_CASE_METHOD(TestAuditFollower,
                 "A restarted follower resumes from its store without a duplicate",
                 "[AuditFollower][testResume]")
{
    // the first run stores 10 records
    fillShard(10);
    startServer();
    startFollower(getOptions(false));
    REQUIRE(waitForHead(10));
    follower->stop();
    follower.reset(nullptr);

    // the shard goes on while the follower is down, the range fill may already run when the head is read
    fillShard(13);
    startFollower(getOptions(false));
    REQUIRE(follower->getHeadSequence(0) >= static_cast<uint64_t>(10));
    REQUIRE(waitForHead(13));
    REQUIRE(follower->getStoredCount() == static_cast<uint64_t>(13));

    // the three records come by range request or, when the feed of the server was faster, from the feed
    REQUIRE(follower->getFilledCount() <= static_cast<uint64_t>(3));
    follower->stop();
    std::vector<LedgerMessages::AuditRecord> storedRecords;
    REQUIRE(readStore(storedRecords));
    REQUIRE(storedRecords.size() == static_cast<size_t>(13));
}

TEST_CASE_METHOD(TestAuditFollower,
                 "A record after a gap waits and the range request fills the gap",
                 "[AuditFollower][testGapFill]")
{
    // the follower is at 10, the feed of the test has the records 11 and 13 only
    fillShard(10);
    startServer();
    startFeed();
    startFollower(getOptions(true));
    REQUIRE(waitForHead(10));
    REQUIRE(waitForSubscription());
    fillShard(13);
    const std::vector<LedgerMessages::AuditRecord> records = getRecords(11);
    publishRecord(records.at(0));
    REQUIRE(waitForHead(11));
    publishRecord(records.at(2));

    // record 12 comes from the range request, record 13 leaves the waiting list
    REQUIRE(waitForHead(13));
    REQUIRE(follower->getStoredCount() == static_cast<uint64_t>(13));
    REQUIRE(follower->getFilledCount() == static_cast<uint64_t>(11));
    REQUIRE(follower->getBrokenCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestAuditFollower,
                 "A gap of the publication sequence starts a range request",
                 "[AuditFollower][testSequenceGap]")
{
    // the follower is at 11 through the feed of the test, record 12 is in the outbox only
    fillShard(10);
    startServer();
    startFeed();
    startFollower(getOptions(true));
    REQUIRE(waitForHead(10));
    REQUIRE(waitForSubscription());
    fillShard(12);
    const std::vector<LedgerMessages::AuditRecord> records = getRecords(11);
    publishRecord(records.at(0));
    REQUIRE(waitForHead(11));
    REQUIRE(follower->getFilledCount() == static_cast<uint64_t>(10));

    // the next publication carries the topic sequence 3, so publication 2 was lost on the way
    const std::string topic = "audit/shard-0";
    const Envelope::Envelope envelope(0x7FFF, 3, hostClock.getWallTime(), std::vector<uint8_t>());
    const std::vector<uint8_t> &envelopeBytes = envelope.getBytes();
    std::vector<zmq::message_t> frames;
    frames.emplace_back(topic.data(), topic.size());
    frames.emplace_back(envelopeBytes.data(), envelopeBytes.size());
    REQUIRE(feed->getSocket().send(frames, true) == Definitions::SocketStatusType::SENT);

    // the gap alone fetches record 12, which no publication carried
    REQUIRE(waitForHead(12));
    REQUIRE(follower->getFilledCount() == static_cast<uint64_t>(11));
    REQUIRE(follower->getBrokenCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestAuditFollower,
                 "A head newer than the chain starts a range request for a lost tail",
                 "[AuditFollower][testNewerHead]")
{
    // the feed of the test only publishes the head 13, no record
    fillShard(10);
    startServer();
    startFeed();
    startFollower(getOptions(true));
    REQUIRE(waitForHead(10));
    REQUIRE(waitForSubscription());
    fillShard(13);
    const std::vector<LedgerMessages::AuditRecord> records = getRecords(13);
    publishHead(13, records.at(0).getRecordHash());
    REQUIRE(waitForHead(13));
    REQUIRE(follower->getFilledCount() == static_cast<uint64_t>(13));
    REQUIRE(follower->getBrokenCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestAuditFollower,
                 "A forged record breaks the chain, is never stored and stops the following",
                 "[AuditFollower][testForgedRecord]")
{
    // the follower is at 10
    fillShard(10);
    startServer();
    startFeed();
    startFollower(getOptions(true));
    REQUIRE(waitForHead(10));
    REQUIRE(waitForSubscription());
    fillShard(12);
    const std::vector<LedgerMessages::AuditRecord> records = getRecords(11);

    // the publisher sends record 11 with a wrong hash
    publishRecord(getForgedRecord(records.at(0)));
    REQUIRE(TestSupport::waitFor([this]() { return follower->getBrokenCount() == 1; }));
    REQUIRE(follower->getHeadSequence(0) == static_cast<uint64_t>(10));

    // the real records that follow are not taken, the shard is no longer followed
    publishRecord(records.at(0));
    publishRecord(records.at(1));
    publishHead(12, records.at(1).getRecordHash());
    REQUIRE_FALSE(TestSupport::waitFor([this]() { return follower->getHeadSequence(0) > 10; }));
    follower->stop();
    std::vector<LedgerMessages::AuditRecord> storedRecords;
    REQUIRE(readStore(storedRecords));
    REQUIRE(storedRecords.size() == static_cast<size_t>(10));
    REQUIRE(follower->getBrokenCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestAuditFollower,
                 "A head with the sequence of the chain and another hash breaks the chain",
                 "[AuditFollower][testForgedHead]")
{
    // the follower is at 10
    fillShard(10);
    startServer();
    startFeed();
    startFollower(getOptions(true));
    REQUIRE(waitForHead(10));
    REQUIRE(waitForSubscription());

    // the same sequence with another hash is a fork of the publisher
    const std::vector<LedgerMessages::AuditRecord> records = getRecords(10);
    publishHead(10, getForgedRecord(records.at(0)).getRecordHash());
    REQUIRE(TestSupport::waitFor([this]() { return follower->getBrokenCount() == 1; }));
    REQUIRE(follower->getHeadSequence(0) == static_cast<uint64_t>(10));
}

TEST_CASE_METHOD(TestAuditFollower,
                 "A malformed record is dropped and a duplicate is ignored without a break",
                 "[AuditFollower][testMalformedAndDuplicate]")
{
    // the follower is at 10
    fillShard(10);
    startServer();
    startFeed();
    startFollower(getOptions(true));
    REQUIRE(waitForHead(10));
    REQUIRE(waitForSubscription());
    fillShard(11);
    const std::vector<LedgerMessages::AuditRecord> records = getRecords(10);

    // bytes that are no record, then record 10 again, then the real record 11
    REQUIRE(feed->publish("audit/shard-0",
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::AUDIT_RECORD),
                          std::vector<uint8_t>({0xC1, 0x00, 0x01}))
            == Definitions::SocketStatusType::SENT);
    publishRecord(records.at(0));
    publishRecord(records.at(1));
    REQUIRE(waitForHead(11));
    REQUIRE(follower->getStoredCount() == static_cast<uint64_t>(11));
    REQUIRE(follower->getBrokenCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestAuditFollower,
                 "A store that does not verify breaks the shard at the start and stays unchanged",
                 "[AuditFollower][testBrokenStore]")
{
    // the store holds a record with a forged hash at its fourth place
    fillShard(10);
    startServer();
    std::vector<LedgerMessages::AuditRecord> records = getRecords(1);
    records.erase(records.begin() + 5, records.end());
    records.at(3) = getForgedRecord(records.at(3));
    writeStore(records);
    std::vector<MessageJournal::JournalRecord> before;
    size_t skippedByteCount = 0;
    REQUIRE(MessageJournal::readJournalRecords(storePath, before, skippedByteCount));
    startFollower(getOptions(false));

    // the shard is not followed and nothing is appended
    REQUIRE(TestSupport::waitFor([this]() { return follower->getBrokenCount() == 1; }));
    follower->stop();
    std::vector<MessageJournal::JournalRecord> after;
    REQUIRE(MessageJournal::readJournalRecords(storePath, after, skippedByteCount));
    REQUIRE(after.size() == before.size());
}

TEST_CASE_METHOD(TestAuditFollower,
                 "A store with a copy of its head after a failed write resumes without a break",
                 "[AuditFollower][testStoreHeadCopy]")
{
    // the store holds the records 1 to 6 with record 6 twice
    fillShard(8);
    startServer();
    std::vector<LedgerMessages::AuditRecord> records = getRecords(1);
    records.erase(records.begin() + 6, records.end());
    records.push_back(records.back());
    writeStore(records);

    // the follower resumes at 6 and fetches only 7 and 8, the range fill may already run when the head is read
    startFollower(getOptions(false));
    REQUIRE(follower->getHeadSequence(0) >= static_cast<uint64_t>(6));
    REQUIRE(waitForHead(8));
    REQUIRE(follower->getStoredCount() == static_cast<uint64_t>(8));
    REQUIRE(follower->getFilledCount() == static_cast<uint64_t>(2));
    REQUIRE(follower->getBrokenCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(
    TestAuditFollower,
    "The follower does not start without endpoints, with a store it can not write or without keys",
    "[AuditFollower][testStartFailures]")
{
    // no endpoints
    fillShard(2);
    startServer();
    AuditFollower::AuditFollowerOptions auditFollowerOptions = getOptions(false);
    AuditFollower::AuditFollowerOptions noFeed = auditFollowerOptions;
    noFeed.followEndpoints.clear();
    follower.reset(new AuditFollower::AuditFollower(*followerContext, hostClock, noFeed));
    REQUIRE_FALSE(follower->start());
    AuditFollower::AuditFollowerOptions noServer = auditFollowerOptions;
    noServer.serverEndpoints.clear();
    follower.reset(new AuditFollower::AuditFollower(*followerContext, hostClock, noServer));
    REQUIRE_FALSE(follower->start());

    // a store in a directory that does not exist
    AuditFollower::AuditFollowerOptions badStore = auditFollowerOptions;
    badStore.storePath = "netcom_test_no_such_directory/audit.journal";
    follower.reset(new AuditFollower::AuditFollower(*followerContext, hostClock, badStore));
    REQUIRE_FALSE(follower->start());

    // a secured follower without its key files
    AuditFollower::AuditFollowerOptions noKeys = auditFollowerOptions;
    noKeys.secured = true;
    noKeys.keyDirectory = ".";
    noKeys.keyName = "netcom_test_no_such_auditor";
    noKeys.serverKeyName = "netcom_test_no_such_server";
    follower.reset(new AuditFollower::AuditFollower(*followerContext, hostClock, noKeys));
    REQUIRE_FALSE(follower->start());
    REQUIRE_FALSE(follower->getRunning());
}

TEST_CASE_METHOD(TestAuditFollower,
                 "Audit options give the options of a follower",
                 "[AuditFollower][getAuditFollowerOptions]")
{
    // the defaults follow the port table of the shards
    CommandLine::CommandLine commandLine("netcom_test", "1");
    AuditFollower::addAuditOptions(commandLine, LedgerSettings::DEFAULT_AUDIT_STORE_PATH);
    std::string reason;
    REQUIRE(commandLine.parseArguments({"--shards", "2", "--insecure", "--seed", "7"}, reason)
            == CommandLine::ParseStatusType::PARSED);
    AuditFollower::AuditFollowerOptions auditFollowerOptions;
    REQUIRE(AuditFollower::getAuditFollowerOptions(commandLine, auditFollowerOptions, reason));
    REQUIRE(auditFollowerOptions.followEndpoints
            == std::vector<std::string>({"tcp://127.0.0.1:5572", "tcp://127.0.0.1:5573"}));
    REQUIRE(auditFollowerOptions.serverEndpoints.size() == static_cast<size_t>(2));
    REQUIRE(auditFollowerOptions.storePath == LedgerSettings::DEFAULT_AUDIT_STORE_PATH);
    REQUIRE_FALSE(auditFollowerOptions.secured);
    REQUIRE(auditFollowerOptions.seed == static_cast<uint32_t>(7));

    // feeds that --shards counts otherwise are refused with the reason
    CommandLine::CommandLine mismatchLine("netcom_test", "1");
    AuditFollower::addAuditOptions(mismatchLine, "forward.journal");
    REQUIRE(mismatchLine.parseArguments({"--follow", "tcp://127.0.0.1:1", "--shards", "2"}, reason)
            == CommandLine::ParseStatusType::PARSED);
    REQUIRE_FALSE(
        AuditFollower::getAuditFollowerOptions(mismatchLine, auditFollowerOptions, reason));
    REQUIRE(reason == "--follow names 1 feeds, --shards says another number");
}
