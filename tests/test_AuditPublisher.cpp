#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/ledger/include/AccountBook.h"
#include "../apps/ledger/include/AuditPublisher.h"
#include "../apps/ledger/include/LedgerDatabase.h"
#include "../apps/ledger/include/LedgerDefinitions.h"
#include "../apps/ledger/include/LedgerMessages.h"
#include "../apps/ledger/include/LedgerSettings.h"
#include "../apps/ledger/include/Money.h"
#include "../core/include/Definitions.h"
#include "../core/include/HostClock.h"
#include "../patterns/include/Subscriber.h"
#include "../patterns/include/SubscriberHandler.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * Publication of the audit feed that the handler recorded.
 */
struct FeedPublication
{
    std::string topic;         // topic of the publication
    uint64_t requestId = 0;    // request id of the envelope, the sequence of the topic
    uint16_t messageType = 0;  // message type of the envelope
    std::vector<uint8_t> body; // body of the envelope
};

class FeedHandler final : public SubscriberHandler::SubscriberHandler
{
public:
    /*
     * Handler that records the publications of the audit feed.
     */
    FeedHandler()
        : SubscriberHandler::SubscriberHandler()
        , publications()
    {}
    ~FeedHandler() final = default;

    // delete copy and move operators
    FeedHandler(const FeedHandler &) = delete;
    FeedHandler &operator=(const FeedHandler &) = delete;
    FeedHandler(FeedHandler &&) = delete;
    FeedHandler &operator=(FeedHandler &&) = delete;

public:
    /*
     * Record the publication.
     */
    void onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope) final
    {
        // keep track of the publication
        FeedPublication publication;
        publication.topic = topic;
        publication.requestId = envelope.getRequestId();
        publication.messageType = envelope.getMessageType();
        publication.body = envelope.getBody();
        this->publications.push_back(publication);
    }

    /*
     * Ignore a gap, the tests read the sequences themselves.
     */
    void onReceivedGap([[maybe_unused]] const std::string &topic,
                       [[maybe_unused]] uint64_t firstMissing,
                       [[maybe_unused]] uint64_t lastMissing) final
    {
        // nothing to do
    }

public:
    /*
     * Get the recorded publications.
     */
    [[nodiscard]] const std::vector<FeedPublication> &getPublications() const
    {
        // expose the publications
        return this->publications;
    }

private:
    std::vector<FeedPublication> publications; // publications in the order of their arrival
};

} // namespace

class TestAuditPublisher
{
public:
    /*
     * Audit publisher test fixture.
     */
    TestAuditPublisher()
        : databasePath("netcom_test_audit_publisher.db")
        , hostClock()
        , context(new Context::Context())
        , handler()
        , writer()
        , keyNumber(1)
        , audit()
    {
        // start without files of an earlier run
        this->removeFiles();
    }
    ~TestAuditPublisher()
    {
        // stop the publisher before the files and the context go
        this->audit.reset(nullptr);
        this->writer.reset(nullptr);
        this->removeFiles();
    }

    /*
     * Remove the files of the fixture, with the WAL and shared memory files of the databases.
     */
    void removeFiles() const
    {
        // a file that does not exist is not an error here
        const std::vector<std::string> paths(
            {this->databasePath, this->databasePath + "-wal", this->databasePath + "-shm"});
        std::for_each(paths.cbegin(), paths.cend(), [](const std::string &path) {
            [[maybe_unused]] const int result = std::remove(path.c_str());
        });
    }

    /*
     * Open the writer connection of the shard, the way a worker does.
     */
    void openWriter(const std::string &shardName)
    {
        // the file is created at the first open
        this->writer.reset(
            new LedgerDatabase::LedgerDatabase(this->databasePath,
                                               shardName,
                                               LedgerDefinitions::SynchronousType::NORMAL,
                                               0));
        REQUIRE(this->writer->open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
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
     * Run one operation in one transaction of the writer and commit it, or leave the transaction open.
     */
    void post(const std::vector<std::string> &accountNames,
              const std::function<LedgerDefinitions::LedgerStatusType(
                  AccountBook::AccountBook &, AccountBook::BookEntry &)> &operation,
              const bool commit)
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
        if (commit) {
            REQUIRE(this->writer->commitTransaction()
                    == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        }
    }

    /*
     * Open the accounts alice and bob, two records.
     */
    void postOpenings()
    {
        // alice has money, bob has none
        this->post(
            std::vector<std::string>({"alice"}),
            [](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                return accountBook.openAccount("alice",
                                               TEXT_OWNER,
                                               Money::Money(1000000, "EUR"),
                                               bookEntry);
            },
            true);
        this->post(
            std::vector<std::string>({"bob"}),
            [](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                return accountBook.openAccount("bob", "owner", Money::Money(0, "EUR"), bookEntry);
            },
            true);
    }

    /*
     * Post transfers from alice to bob and commit every one, or leave the last one uncommitted.
     */
    void postTransfers(const size_t count, const bool commitLast)
    {
        // one entry per transfer
        for (size_t index = 0; index < count; ++index) {
            this->post(
                std::vector<std::string>({"alice", "bob"}),
                [](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                    return accountBook.transfer("alice", "bob", Money::Money(10, "EUR"), bookEntry);
                },
                commitLast || index + 1 < count);
        }
    }

    /*
     * Create the audit publisher of the fixture on a unique in-process endpoint.
     */
    void createPublisher(
        const std::string &shardName,
        const std::string &endpoint,
        const SocketOptions::SocketOptions &socketOptions = SocketOptions::SocketOptions())
    {
        // the real clock drives the polls
        this->audit.reset(new AuditPublisher::AuditPublisher(*this->context,
                                                             this->hostClock,
                                                             this->databasePath,
                                                             shardName,
                                                             endpoint,
                                                             socketOptions));
    }

    /*
     * Open a subscriber on the feed and subscribe to every audit topic.
     */
    void openSubscriber(
        std::unique_ptr<Subscriber::Subscriber> &subscriber,
        const std::string &endpoint,
        const SocketOptions::SocketOptions &socketOptions = SocketOptions::SocketOptions())
    {
        // connect first, subscribe next
        subscriber.reset(new Subscriber::Subscriber(*this->context, this->handler, "feed", false));
        REQUIRE(subscriber->open(endpoint, socketOptions)
                == Definitions::SocketStatusType::CONNECTED);
        REQUIRE(subscriber->subscribe(LedgerDefinitions::AUDIT_TOPIC_PREFIX)
                == Definitions::SocketStatusType::OPENED);
    }

    /*
     * Hand the waiting messages to the subscriber and get the number of publications of a message type.
     */
    [[nodiscard]] size_t drainAndCount(Subscriber::Subscriber &subscriber,
                                       const uint16_t messageType)
    {
        // read until the socket is empty
        std::vector<zmq::message_t> frames;
        while (subscriber.getSocket().receive(frames, true)
               == Definitions::SocketStatusType::RECEIVED) {
            [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                = subscriber.onReceivedMessage(frames);
        }
        const std::vector<FeedPublication> &publications = this->handler.getPublications();
        return static_cast<size_t>(std::count_if(publications.cbegin(),
                                                 publications.cend(),
                                                 [messageType](const FeedPublication &publication) {
                                                     return publication.messageType == messageType;
                                                 }));
    }

    /*
     * Get the audit sequences of the published records in the order of their arrival.
     */
    [[nodiscard]] std::vector<uint64_t> getRecordSequences() const
    {
        // decode every record publication with the chain
        std::vector<uint64_t> sequences;
        const std::vector<FeedPublication> &publications = this->handler.getPublications();
        size_t index = 0;
        while (index < publications.size()) {
            const FeedPublication &publication = publications.at(index);
            if (publication.messageType
                == LedgerDefinitions::fromLedgerMessageType(
                    LedgerDefinitions::LedgerMessageType::AUDIT_RECORD)) {
                const LedgerMessages::AuditRecord auditRecord(publication.body.data(),
                                                              publication.body.size());
                const std::vector<uint8_t> &entryBytes = auditRecord.getEntryBytes();
                const LedgerMessages::AuditEntry auditEntry(entryBytes.data(), entryBytes.size());
                sequences.push_back(auditEntry.getSequence());
            }
            ++index;
        }
        return sequences;
    }

    // delete copy and move operators
    TestAuditPublisher(const TestAuditPublisher &other) = delete;
    TestAuditPublisher &operator=(const TestAuditPublisher &other) = delete;
    TestAuditPublisher(TestAuditPublisher &&other) noexcept = delete;
    TestAuditPublisher &operator=(TestAuditPublisher &&other) noexcept = delete;

protected:
    static inline const std::string TEXT_OWNER = "owner"; // text that the lines of the tests use
    static inline const std::string TEXT_SCOPE = "scope"; // text that the lines of the tests use

    const std::string databasePath;                         // database file of a test
    HostClock::HostClock hostClock;                         // real clock of the publisher
    std::unique_ptr<Context::Context> context;              // context of the sockets
    FeedHandler handler;                                    // handler of the subscriber
    std::unique_ptr<LedgerDatabase::LedgerDatabase> writer; // writer connection of the test
    uint64_t keyNumber;                                     // number of the next request key
    std::unique_ptr<AuditPublisher::AuditPublisher> audit;  // publisher under test
};

TEST_CASE_METHOD(TestAuditPublisher,
                 "The publisher publishes committed records in order after its start",
                 "[AuditPublisher][testPublishes]")
{
    // the shard has 2 records before the start, the feed starts at its head
    openWriter("shard-0");
    postOpenings();
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("audit-publisher");
    createPublisher("shard-0", endpoint);
    REQUIRE(audit->start());
    REQUIRE(audit->getEndpoint() == endpoint);
    REQUIRE(audit->getPublishedSequence() == static_cast<uint64_t>(2));
    std::unique_ptr<Subscriber::Subscriber> subscriber;
    openSubscriber(subscriber, endpoint);

    // the first head proves the subscription, the slow joiner lost nothing that matters after it
    const uint16_t headType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::AUDIT_HEAD);
    const uint16_t recordType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::AUDIT_RECORD);
    REQUIRE(TestSupport::waitFor(
        [this, &subscriber, headType]() { return drainAndCount(*subscriber, headType) >= 1; }));
    postTransfers(5, true);
    REQUIRE(TestSupport::waitFor(
        [this, &subscriber, recordType]() { return drainAndCount(*subscriber, recordType) >= 5; }));

    // the records 3 to 7 came once each in order, the topic is the shard
    const std::vector<uint64_t> sequences = getRecordSequences();
    REQUIRE(sequences == std::vector<uint64_t>({3, 4, 5, 6, 7}));
    REQUIRE(audit->getPublishedSequence() == static_cast<uint64_t>(7));
    REQUIRE(audit->getPublishedCount() == static_cast<uint64_t>(5));
    REQUIRE(handler.getPublications().front().topic == "audit/shard-0");

    // the sequence of the topic is the envelope request id, it counts the heads too and has no hole
    const std::vector<FeedPublication> &publications = handler.getPublications();
    REQUIRE(publications.size() > sequences.size());
    REQUIRE(publications.back().requestId - publications.front().requestId + 1
            == static_cast<uint64_t>(publications.size()));
}

TEST_CASE_METHOD(TestAuditPublisher,
                 "The head carries the published sequence and the hash of the newest record",
                 "[AuditPublisher][testHead]")
{
    // a shard with 3 records
    openWriter("shard-0");
    postOpenings();
    postTransfers(1, true);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("audit-publisher");
    createPublisher("shard-0", endpoint);
    REQUIRE(audit->start());
    std::unique_ptr<Subscriber::Subscriber> subscriber;
    openSubscriber(subscriber, endpoint);
    const uint16_t headType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::AUDIT_HEAD);
    REQUIRE(TestSupport::waitFor(
        [this, &subscriber, headType]() { return drainAndCount(*subscriber, headType) >= 1; }));

    // the head names the shard and equals the head of the outbox
    const FeedPublication &publication = handler.getPublications().back();
    const LedgerMessages::AuditHead auditHead(publication.body.data(), publication.body.size());
    REQUIRE(auditHead.getValid());
    REQUIRE(auditHead.getShardName() == "shard-0");
    REQUIRE(auditHead.getHeadSequence() == static_cast<uint64_t>(3));
    uint64_t headSequence = 0;
    std::vector<uint8_t> headHash;
    REQUIRE(writer->getAuditHead(headSequence, headHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    const bool sameHash = auditHead.getHeadHash() == headHash; // raw bytes break the reporter
    REQUIRE(sameHash);

    // heads repeat every period while nothing is written
    REQUIRE(TestSupport::waitFor(
        [this, &subscriber, headType]() { return drainAndCount(*subscriber, headType) >= 2; }));
    REQUIRE(audit->getPublishedCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestAuditPublisher,
                 "The publisher never publishes a record that is not committed",
                 "[AuditPublisher][testUncommitted]")
{
    // an open transaction holds one record
    openWriter("shard-0");
    postOpenings();
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("audit-publisher");
    createPublisher("shard-0", endpoint);
    REQUIRE(audit->start());
    std::unique_ptr<Subscriber::Subscriber> subscriber;
    openSubscriber(subscriber, endpoint);
    const uint16_t headType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::AUDIT_HEAD);
    const uint16_t recordType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::AUDIT_RECORD);
    REQUIRE(TestSupport::waitFor(
        [this, &subscriber, headType]() { return drainAndCount(*subscriber, headType) >= 1; }));
    postTransfers(1, false);

    // two heads later the record is still not out
    const size_t headCount = drainAndCount(*subscriber, headType);
    REQUIRE(TestSupport::waitFor([this, &subscriber, headType, headCount]() {
        return drainAndCount(*subscriber, headType) >= headCount + 2;
    }));
    REQUIRE(drainAndCount(*subscriber, recordType) == static_cast<size_t>(0));
    REQUIRE(audit->getPublishedSequence() == static_cast<uint64_t>(2));

    // the commit releases it
    REQUIRE(writer->commitTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(TestSupport::waitFor(
        [this, &subscriber, recordType]() { return drainAndCount(*subscriber, recordType) >= 1; }));
    REQUIRE(getRecordSequences() == std::vector<uint64_t>({3}));
}

TEST_CASE_METHOD(TestAuditPublisher,
                 "A rolled back transaction never reaches the feed and its sequence is reused",
                 "[AuditPublisher][testRolledBack]")
{
    // the first transfer is rolled back, the second one commits
    openWriter("shard-0");
    postOpenings();
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("audit-publisher");
    createPublisher("shard-0", endpoint);
    REQUIRE(audit->start());
    std::unique_ptr<Subscriber::Subscriber> subscriber;
    openSubscriber(subscriber, endpoint);
    const uint16_t headType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::AUDIT_HEAD);
    const uint16_t recordType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::AUDIT_RECORD);
    REQUIRE(TestSupport::waitFor(
        [this, &subscriber, headType]() { return drainAndCount(*subscriber, headType) >= 1; }));
    postTransfers(1, false);
    writer->rollbackTransaction();
    postTransfers(1, true);
    REQUIRE(TestSupport::waitFor(
        [this, &subscriber, recordType]() { return drainAndCount(*subscriber, recordType) >= 1; }));
    REQUIRE(getRecordSequences() == std::vector<uint64_t>({3}));
}

TEST_CASE_METHOD(
    TestAuditPublisher,
    "A restart publishes from the head again and never repeats a record of the first run",
    "[AuditPublisher][testRestart]")
{
    // the first run publishes record 3
    openWriter("shard-0");
    postOpenings();
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("audit-publisher");
    createPublisher("shard-0", endpoint);
    REQUIRE(audit->start());
    std::unique_ptr<Subscriber::Subscriber> subscriber;
    openSubscriber(subscriber, endpoint);
    const uint16_t headType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::AUDIT_HEAD);
    const uint16_t recordType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::AUDIT_RECORD);
    REQUIRE(TestSupport::waitFor(
        [this, &subscriber, headType]() { return drainAndCount(*subscriber, headType) >= 1; }));
    postTransfers(1, true);
    REQUIRE(TestSupport::waitFor(
        [this, &subscriber, recordType]() { return drainAndCount(*subscriber, recordType) >= 1; }));

    // stop closes the endpoint, the new run starts at the head 3 and publishes the next record only
    audit->stop();
    REQUIRE_FALSE(audit->getRunning());
    REQUIRE(audit->getEndpoint().empty());
    subscriber.reset(nullptr);
    audit.reset(nullptr);
    postTransfers(1, true);
    createPublisher("shard-0", endpoint);
    REQUIRE(audit->start());
    REQUIRE(audit->getPublishedSequence() == static_cast<uint64_t>(4));
    openSubscriber(subscriber, endpoint);
    REQUIRE(TestSupport::waitFor(
        [this, &subscriber, headType]() { return drainAndCount(*subscriber, headType) >= 2; }));
    postTransfers(1, true);
    REQUIRE(TestSupport::waitFor(
        [this, &subscriber, recordType]() { return drainAndCount(*subscriber, recordType) >= 2; }));
    REQUIRE(getRecordSequences() == std::vector<uint64_t>({3, 5}));
}

TEST_CASE_METHOD(TestAuditPublisher,
                 "More records than one poll takes are all published in order",
                 "[AuditPublisher][testManyRecords]")
{
    // twice the limit of one poll plus a few
    openWriter("shard-0");
    postOpenings();
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("audit-publisher");

    // a queue as long as the burst, a smaller one drops publications and the follower fills the gap
    SocketOptions::SocketOptions socketOptions;
    socketOptions.sendHighWaterMark = 100000;
    socketOptions.receiveHighWaterMark = 100000;
    createPublisher("shard-0", endpoint, socketOptions);
    REQUIRE(audit->start());
    std::unique_ptr<Subscriber::Subscriber> subscriber;
    openSubscriber(subscriber, endpoint, socketOptions);
    const uint16_t headType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::AUDIT_HEAD);
    const uint16_t recordType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::AUDIT_RECORD);
    REQUIRE(TestSupport::waitFor(
        [this, &subscriber, headType]() { return drainAndCount(*subscriber, headType) >= 1; }));
    static constexpr size_t recordCount = 2 * LedgerSettings::MAXIMUM_BUFFERED_AUDIT_RECORD_COUNT
                                          + 7;
    postTransfers(recordCount, true);
    REQUIRE(TestSupport::waitFor([this, &subscriber, recordType]() {
        return drainAndCount(*subscriber, recordType) >= recordCount;
    }));
    const std::vector<uint64_t> sequences = getRecordSequences();
    REQUIRE(sequences.size() == recordCount);
    size_t index = 0;
    while (index < sequences.size()) {
        REQUIRE(sequences.at(index) == static_cast<uint64_t>(index + 3));
        ++index;
    }
}

TEST_CASE_METHOD(TestAuditPublisher,
                 "The publisher does not start for a database of another shard or a bad endpoint",
                 "[AuditPublisher][testStartFailures]")
{
    // the file belongs to shard-0
    openWriter("shard-0");
    postOpenings();
    createPublisher("shard-1", TestSupport::getUniqueInprocEndpoint("audit-publisher"));
    REQUIRE_FALSE(audit->start());
    REQUIRE_FALSE(audit->getRunning());
    REQUIRE(audit->getEndpoint().empty());

    // a database that does not exist is refused and nothing is created
    audit.reset(nullptr);
    createPublisher("shard-0", TestSupport::getUniqueInprocEndpoint("audit-publisher"));
    writer.reset(nullptr);
    removeFiles();
    REQUIRE_FALSE(audit->start());
    const std::ifstream created(databasePath, std::ios::in | std::ios::binary);
    REQUIRE_FALSE(created.is_open());

    // an endpoint that can not bind is refused
    audit.reset(nullptr);
    openWriter("shard-0");
    createPublisher("shard-0", "tcp://999.999.999.999:1");
    REQUIRE_FALSE(audit->start());
    REQUIRE_FALSE(audit->getRunning());
}

TEST_CASE_METHOD(TestAuditPublisher,
                 "A feed publishes on the topic of its shard only",
                 "[AuditPublisher][testOwnTopic]")
{
    // the publisher of shard-0 runs
    openWriter("shard-0");
    postOpenings();
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("audit-publisher");
    createPublisher("shard-0", endpoint);
    REQUIRE(audit->start());
    std::unique_ptr<Subscriber::Subscriber> subscriber;
    openSubscriber(subscriber, endpoint);
    const uint16_t headType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::AUDIT_HEAD);
    REQUIRE(TestSupport::waitFor(
        [this, &subscriber, headType]() { return drainAndCount(*subscriber, headType) >= 1; }));

    // a subscriber of another prefix hears nothing from this feed
    Subscriber::Subscriber other(*context, handler, "other", false);
    REQUIRE(other.open(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(other.subscribe("audit/shard-1") == Definitions::SocketStatusType::OPENED);
    const size_t publicationCount = handler.getPublications().size();
    REQUIRE(TestSupport::waitFor(
        [this, &subscriber, headType]() { return drainAndCount(*subscriber, headType) >= 2; }));
    std::vector<zmq::message_t> frames;
    REQUIRE_FALSE(other.getSocket().receive(frames, true)
                  == Definitions::SocketStatusType::RECEIVED);
    REQUIRE(handler.getPublications().size() > publicationCount);

    // every publication of the feed carries the topic of its shard
    const std::vector<FeedPublication> &publications = handler.getPublications();
    REQUIRE(std::all_of(publications.cbegin(),
                        publications.cend(),
                        [](const FeedPublication &publication) {
                            return publication.topic == "audit/shard-0";
                        }));
}
