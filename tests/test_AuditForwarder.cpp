#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>
#include <zmq.hpp>

#include "../apps/ledger/include/AccountBook.h"
#include "../apps/ledger/include/AuditChain.h"
#include "../apps/ledger/include/AuditForwarder.h"
#include "../apps/ledger/include/FluentForward.h"
#include "../apps/ledger/include/LedgerDefinitions.h"
#include "../apps/ledger/include/LedgerMessages.h"
#include "../apps/ledger/include/LedgerSettings.h"
#include "../core/include/Definitions.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../message/include/MessageInspector.h"
#include "../message/include/MessageJournal.h"
#include "../message/include/MessageWriter.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../tests/TestSupport.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestAuditForwarder
{
public:
    /*
     * Audit forwarder test fixture: a store that the test fills like the audit follower and a STREAM socket as Fluentd.
     * The test reads the chunks of the forwarder, compares them with the forms of the records and answers the acks.
     */
    TestAuditForwarder()
        : storePath("netcom_test_audit_forwarder.journal")
        , checkpointPath("netcom_test_audit_forwarder.checkpoint")
        , hostClock()
        , context()
        , fluentdSocket(context, Definitions::SocketType::STREAM, "fluentd")
        , auditChains()
        , auditEvents()
        , routingId()
        , receivedBytes()
        , auditForwarder()
    {
        // start without files of an earlier run, Fluentd listens on a free port
        this->removeFiles();
        REQUIRE(this->fluentdSocket.open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->fluentdSocket.bind(TestSupport::getWildcardEndpoint())
                == Definitions::SocketStatusType::BOUND);
    }

    ~TestAuditForwarder()
    {
        // the thread ends before the files go
        this->auditForwarder.reset(nullptr);
        this->fluentdSocket.close();
        this->removeFiles();
    }

    /*
     * Remove the store and the checkpoint.
     */
    void removeFiles() const
    {
        // a file that does not exist is not an error here
        [[maybe_unused]] const int storeResult = std::remove(this->storePath.c_str());
        [[maybe_unused]] const int checkpointResult = std::remove(this->checkpointPath.c_str());
    }

    /*
     * Seal deposits as the next records of a shard and append them to the store, as the audit follower does.
     */
    void appendRecords(const std::string &shardName, const size_t recordCount)
    {
        // every shard has its own chain
        std::unique_ptr<AuditChain::AuditChain> &auditChain = this->auditChains[shardName];
        if (!auditChain) {
            auditChain.reset(new AuditChain::AuditChain(shardName));
        }
        MessageJournal::MessageJournal auditStore(this->storePath, true);
        REQUIRE(auditStore.open());
        for (size_t index = 0; index < recordCount; ++index) {
            const uint64_t sequence = auditChain->getHeadSequence() + 1;
            const int64_t amount = 100 * static_cast<int64_t>(sequence);
            AccountBook::BookEntry bookEntry;
            bookEntry.entryKindType = LedgerDefinitions::EntryKindType::DEPOSIT;
            bookEntry.accountName = "alice";
            bookEntry.currencyCode = "EUR";
            bookEntry.amount = amount;
            bookEntry.postings = {{"@external:EUR", -amount}, {"alice", amount}};
            const LedgerMessages::AuditEntry
                auditEntry(shardName,
                           sequence,
                           sequence,
                           bookEntry,
                           std::chrono::milliseconds(1700000000000 + amount),
                           std::string(LedgerDefinitions::INSECURE_SCOPE),
                           std::vector<uint8_t>(LedgerDefinitions::REQUEST_KEY_SIZE,
                                                static_cast<uint8_t>(sequence)),
                           "alice");
            LedgerMessages::AuditRecord auditRecord(std::vector<uint8_t>{}, std::vector<uint8_t>{});
            REQUIRE(auditChain->seal(auditEntry, auditRecord));
            REQUIRE(auditStore.append(LedgerDefinitions::fromLedgerRecordType(
                                          LedgerDefinitions::LedgerRecordType::AUDIT_RECORD),
                                      this->hostClock.getWallTime(),
                                      auditRecord.getBytes()));
            FluentForward::AuditEvent auditEvent;
            REQUIRE(FluentForward::getAuditEvent(auditRecord, auditEvent));
            this->auditEvents.push_back(auditEvent);
        }
        auditStore.close();
    }

    /*
     * Start a forwarder that ships the store to the STREAM socket of the test.
     */
    void startForwarder(const size_t batchCount, const std::chrono::milliseconds ackTimeout)
    {
        // a new forwarder reads the checkpoint of the one before
        AuditForwarder::AuditForwarderOptions auditForwarderOptions;
        auditForwarderOptions.storePath = this->storePath;
        auditForwarderOptions.checkpointPath = this->checkpointPath;
        auditForwarderOptions.fluentdEndpoint = this->fluentdSocket.getLastEndpoint();
        auditForwarderOptions.tag = std::string(LedgerSettings::FORWARD_TAG);
        auditForwarderOptions.batchCount = batchCount;
        auditForwarderOptions.ackTimeout = ackTimeout;
        auditForwarderOptions.seed = 1;
        this->auditForwarder.reset(nullptr);
        this->auditForwarder.reset(new AuditForwarder::AuditForwarder(this->context,
                                                                      this->hostClock,
                                                                      auditForwarderOptions));
        REQUIRE(this->auditForwarder->start());
    }

    /*
     * Receive the next message of Fluentd's side, a connection or its end updates the routing id.
     */
    [[nodiscard]] bool receiveFrames(std::vector<zmq::message_t> &frames)
    {
        // a routing id and its data
        return TestSupport::waitFor([this, &frames]() {
            return this->fluentdSocket.receive(frames, true)
                       == Definitions::SocketStatusType::RECEIVED
                   && frames.size() == 2;
        });
    }

    /*
     * Wait for the next connection of the forwarder.
     */
    [[nodiscard]] bool waitForConnection()
    {
        // the zero-length frame of a routing id that is not the current one
        std::vector<zmq::message_t> frames;
        while (this->receiveFrames(frames)) {
            if (frames.back().empty() && frames.front().to_string() != this->routingId) {
                this->routingId = frames.front().to_string();
                this->receivedBytes.clear();
                return true;
            }
        }
        return false;
    }

    /*
     * Receive the next complete message of the forwarder, the bytes may arrive in parts.
     */
    [[nodiscard]] std::vector<uint8_t> receiveMessage()
    {
        // read until one object is complete
        MessageInspector::MessageInspector messageInspector;
        std::vector<zmq::message_t> frames;
        while (true) {
            const Definitions::MessageStatusType messageStatusType
                = messageInspector.inspect(this->receivedBytes.data(), this->receivedBytes.size());
            if (messageStatusType == Definitions::MessageStatusType::DECODED
                || messageStatusType == Definitions::MessageStatusType::TRAILING_BYTES) {
                const size_t size = messageStatusType == Definitions::MessageStatusType::DECODED
                                        ? this->receivedBytes.size()
                                        : messageInspector.getParsedSize();
                const std::vector<uint8_t> message(this->receivedBytes.cbegin(),
                                                   this->receivedBytes.cbegin()
                                                       + static_cast<std::ptrdiff_t>(size));
                this->receivedBytes.erase(this->receivedBytes.cbegin(),
                                          this->receivedBytes.cbegin()
                                              + static_cast<std::ptrdiff_t>(size));
                return message;
            }
            if (!this->receiveFrames(frames)) {
                return {};
            }
            if (frames.front().to_string() == this->routingId) {
                this->receivedBytes.insert(this->receivedBytes.end(),
                                           frames.back().data<uint8_t>(),
                                           frames.back().data<uint8_t>() + frames.back().size());
            }
        }
    }

    /*
     * Send bytes to the forwarder over the current connection.
     */
    void sendBytes(const std::vector<uint8_t> &bytes)
    {
        // the routing id names the connection
        std::vector<zmq::message_t> frames;
        frames.emplace_back(this->routingId.data(), this->routingId.size());
        frames.emplace_back(bytes.data(), bytes.size());
        REQUIRE(this->fluentdSocket.send(frames, false) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Answer a chunk with its ack.
     */
    void sendAck(const std::string &chunkId)
    {
        // the map {"ack": chunk id}
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeMap(1);
        messageWriter.writeString("ack");
        messageWriter.writeString(chunkId);
        this->sendBytes(messageWriter.getBytes());
    }

    /*
     * Get the events of the records from one index up to another one, the last one excluded.
     */
    [[nodiscard]] std::vector<FluentForward::AuditEvent> getEvents(const size_t first,
                                                                   const size_t last) const
    {
        // a part of the appended records
        return std::vector<FluentForward::AuditEvent>(this->auditEvents.cbegin()
                                                          + static_cast<std::ptrdiff_t>(first),
                                                      this->auditEvents.cbegin()
                                                          + static_cast<std::ptrdiff_t>(last));
    }

    /*
     * Get the PackedForward message of events.
     */
    [[nodiscard]] static std::vector<uint8_t> getPacked(
        const std::vector<FluentForward::AuditEvent> &events)
    {
        // the form that the forwarder sends by default
        std::vector<uint8_t> bytes;
        REQUIRE(FluentForward::getForwardBytes(FluentForward::ForwardModeType::PACKED_FORWARD,
                                               LedgerSettings::FORWARD_TAG,
                                               events,
                                               FluentForward::getChunkId(events),
                                               bytes)
                == Definitions::MessageStatusType::DECODED);
        return bytes;
    }

protected:
    const std::string storePath;      // store of the verified records
    const std::string checkpointPath; // checkpoint of the forwarder
    HostClock::HostClock hostClock;   // clock of the forwarder
    Context::Context context;         // context of the sockets
    Socket::Socket fluentdSocket;     // STREAM socket in the role of Fluentd
    std::map<std::string, std::unique_ptr<AuditChain::AuditChain>> auditChains; // chain of every shard
    std::vector<FluentForward::AuditEvent> auditEvents; // events of the appended records
    std::string routingId;                              // routing id of the open connection
    std::vector<uint8_t> receivedBytes;                 // bytes of a message not complete yet
    std::unique_ptr<AuditForwarder::AuditForwarder> auditForwarder; // forwarder under test
};

TEST_CASE_METHOD(TestAuditForwarder,
                 "Checkpoint keeps the highest acknowledged sequence of every shard",
                 "[AuditForwarder][readCheckpoint]")
{
    // a checkpoint that does not exist acknowledged nothing
    std::map<std::string, uint64_t> acknowledgedSequences = {{"shard-9", 9}};
    REQUIRE(AuditForwarder::readCheckpoint(checkpointPath, acknowledgedSequences));
    REQUIRE(acknowledgedSequences.empty());

    // a forwarder writes the sequences of the shards of every acknowledged chunk
    appendRecords("shard-0", 3);
    appendRecords("shard-1", 1);
    startForwarder(10, 2000ms);
    REQUIRE(waitForConnection());
    REQUIRE(receiveMessage() == getPacked(getEvents(0, 4)));
    sendAck(FluentForward::getChunkId(getEvents(0, 4)));
    REQUIRE(TestSupport::waitFor(
        [this]() { return auditForwarder->getAcknowledgedCount() == static_cast<uint64_t>(4); }));
    auditForwarder.reset(nullptr);
    REQUIRE(AuditForwarder::readCheckpoint(checkpointPath, acknowledgedSequences));
    REQUIRE(acknowledgedSequences
            == std::map<std::string, uint64_t>({{"shard-0", 3}, {"shard-1", 1}}));
}

TEST_CASE_METHOD(TestAuditForwarder,
                 "Forwarder ships the store in chunks and waits for each ack",
                 "[AuditForwarder][maintain]")
{
    // three records in chunks of two, one chunk in flight at a time
    appendRecords("shard-0", 3);
    startForwarder(2, 2000ms);
    REQUIRE(waitForConnection());
    REQUIRE(receiveMessage() == getPacked(getEvents(0, 2)));
    REQUIRE(auditForwarder->getReadCount() == static_cast<uint64_t>(3));
    sendAck(FluentForward::getChunkId(getEvents(0, 2)));
    REQUIRE(receiveMessage() == getPacked(getEvents(2, 3)));
    sendAck(FluentForward::getChunkId(getEvents(2, 3)));

    // a record that the follower appends later is read from the growing store
    appendRecords("shard-0", 1);
    REQUIRE(receiveMessage() == getPacked(getEvents(3, 4)));
    sendAck(FluentForward::getChunkId(getEvents(3, 4)));
    REQUIRE(TestSupport::waitFor(
        [this]() { return auditForwarder->getAcknowledgedCount() == static_cast<uint64_t>(4); }));
    REQUIRE(auditForwarder->getSentCount() == static_cast<uint64_t>(3));
    REQUIRE(auditForwarder->getResentCount() == static_cast<uint64_t>(0));
    REQUIRE(auditForwarder->getConnected());
}

TEST_CASE_METHOD(TestAuditForwarder,
                 "Forwarder resends a chunk until its ack arrives",
                 "[AuditForwarder][onReceivedMessage]")
{
    // an ack that does not come brings the same chunk again, a stale ack changes nothing
    appendRecords("shard-0", 2);
    startForwarder(10, 100ms);
    REQUIRE(waitForConnection());
    const std::vector<uint8_t> chunk = getPacked(getEvents(0, 2));
    REQUIRE(receiveMessage() == chunk);
    sendAck("0123456789ABCDEF0123456789ABCDEF");
    REQUIRE(receiveMessage() == chunk);
    REQUIRE(auditForwarder->getResentCount() >= static_cast<uint64_t>(1));
    sendAck(FluentForward::getChunkId(getEvents(0, 2)));
    REQUIRE(TestSupport::waitFor(
        [this]() { return auditForwarder->getAcknowledgedCount() == static_cast<uint64_t>(2); }));

    // a connection that ends brings the chunk in flight again on the next one
    appendRecords("shard-0", 1);
    const std::vector<uint8_t> nextChunk = getPacked(getEvents(2, 3));
    REQUIRE(receiveMessage() == nextChunk);
    std::vector<zmq::message_t> frames;
    frames.emplace_back(routingId.data(), routingId.size());
    frames.emplace_back();
    REQUIRE(fluentdSocket.send(frames, false) == Definitions::SocketStatusType::SENT);
    REQUIRE(waitForConnection());
    REQUIRE(receiveMessage() == nextChunk);
    sendAck(FluentForward::getChunkId(getEvents(2, 3)));
    REQUIRE(TestSupport::waitFor(
        [this]() { return auditForwarder->getAcknowledgedCount() == static_cast<uint64_t>(3); }));
}

TEST_CASE_METHOD(TestAuditForwarder,
                 "Forwarder closes a connection that sends no ack and connects again",
                 "[AuditForwarder][onReceivedMessage]")
{
    // a byte that starts no MessagePack object ends the connection, libzmq opens a new one
    appendRecords("shard-0", 1);
    startForwarder(10, 2000ms);
    REQUIRE(waitForConnection());
    const std::vector<uint8_t> chunk = getPacked(getEvents(0, 1));
    REQUIRE(receiveMessage() == chunk);
    sendBytes(std::vector<uint8_t>({0xC1}));
    REQUIRE(waitForConnection());
    REQUIRE(receiveMessage() == chunk);
    sendAck(FluentForward::getChunkId(getEvents(0, 1)));
    REQUIRE(TestSupport::waitFor(
        [this]() { return auditForwarder->getAcknowledgedCount() == static_cast<uint64_t>(1); }));
}

TEST_CASE_METHOD(TestAuditForwarder,
                 "Forwarder reports an exhausted retry policy and keeps the chunk",
                 "[AuditForwarder][maintain]")
{
    // every attempt of the policy stays unanswered, the chunk goes out again afterwards
    appendRecords("shard-0", 1);
    startForwarder(10, 100ms);
    REQUIRE(waitForConnection());
    const std::vector<uint8_t> chunk = getPacked(getEvents(0, 1));
    const uint32_t attemptCount = Settings::MAXIMUM_RETRY_COUNT + 1;
    for (uint32_t attempt = 0; attempt <= attemptCount; ++attempt) {
        REQUIRE(receiveMessage() == chunk);
    }
    REQUIRE(auditForwarder->getExhaustedCount() == static_cast<uint64_t>(1));
    sendAck(FluentForward::getChunkId(getEvents(0, 1)));
    REQUIRE(TestSupport::waitFor(
        [this]() { return auditForwarder->getAcknowledgedCount() == static_cast<uint64_t>(1); }));
}

TEST_CASE_METHOD(TestAuditForwarder,
                 "Forwarder resumes after a restart from the acknowledged sequences",
                 "[AuditForwarder][openSockets]")
{
    // the first chunk is acknowledged, the second one is lost with the forwarder
    appendRecords("shard-0", 4);
    startForwarder(2, 2000ms);
    REQUIRE(waitForConnection());
    REQUIRE(receiveMessage() == getPacked(getEvents(0, 2)));
    sendAck(FluentForward::getChunkId(getEvents(0, 2)));
    REQUIRE(receiveMessage() == getPacked(getEvents(2, 4)));
    auditForwarder.reset(nullptr);

    // the next forwarder starts behind the acknowledged sequence and sends the same chunk id again
    startForwarder(2, 2000ms);
    REQUIRE(waitForConnection());
    REQUIRE(receiveMessage() == getPacked(getEvents(2, 4)));
    REQUIRE(auditForwarder->getReadCount() == static_cast<uint64_t>(2));
    sendAck(FluentForward::getChunkId(getEvents(2, 4)));
    REQUIRE(TestSupport::waitFor(
        [this]() { return auditForwarder->getAcknowledgedCount() == static_cast<uint64_t>(2); }));
}
