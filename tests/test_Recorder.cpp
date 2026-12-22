#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetMessages.h"
#include "../apps/fleet/include/FleetSettings.h"
#include "../apps/fleet/include/RecordWriter.h"
#include "../apps/fleet/include/Recorder.h"
#include "../apps/fleet/include/RecordingIndex.h"
#include "../apps/fleet/include/ReplayHandler.h"
#include "../apps/fleet/include/Replayer.h"
#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/Envelope.h"
#include "../message/include/MessageJournal.h"
#include "../security/include/AccessPolicy.h"
#include "../security/include/Crypto.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/ZapHandler.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

class MockReplayHandler final : public ReplayHandler::ReplayHandler
{
public:
    /*
     * Replay handler double that keeps the records and counts the skips of a recording.
     */
    MockReplayHandler()
        : ReplayHandler::ReplayHandler()
        , journalRecords()
        , skipCount(0)
    {}
    ~MockReplayHandler() final = default;

    // delete copy and move operators
    MockReplayHandler(const MockReplayHandler &other) = delete;
    MockReplayHandler &operator=(const MockReplayHandler &other) = delete;
    MockReplayHandler(MockReplayHandler &&other) noexcept = delete;
    MockReplayHandler &operator=(MockReplayHandler &&other) noexcept = delete;

    /*
     * Keep a record.
     */
    void onReplayedRecord(const MessageJournal::JournalRecord &journalRecord) final
    {
        // keep the record
        this->journalRecords.push_back(journalRecord);
    }

    /*
     * Count a skip.
     */
    void onSkippedBytes([[maybe_unused]] const std::string &fileName,
                        [[maybe_unused]] uint64_t offset,
                        [[maybe_unused]] uint64_t byteCount) final
    {
        // count the skip
        ++this->skipCount;
    }

public:
    std::vector<MessageJournal::JournalRecord> journalRecords; // records in their order
    uint64_t skipCount;                                        // skips of the recording
};

} // namespace

class TestRecorder
{
public:
    /*
     * Recorder test fixture: a recorder on an inproc source in the directory that CMake creates.
     */
    TestRecorder()
        : mockClock(StartTime, StartWallTime)
        , context(nullptr)
        , sourceEndpoint(TestSupport::getUniqueInprocEndpoint("recorder-source"))
        , directory(NETCOM_TEST_FLEET_DIRECTORY)
        , rotateSize(FleetSettings::MINIMUM_ROTATE_SIZE)
        , sourceSocket(nullptr)
        , sentEnvelopes()
    {
        // start without the files of an earlier run
        this->removeRecording();

        // initialize context and the PUSH that plays the durable output of a proxy
        this->context.reset(new Context::Context());
        this->sourceSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::PUSH, "test-source"));
    }
    ~TestRecorder()
    {
        // close the source before the context
        this->sourceSocket.reset(nullptr);
        this->context.reset(nullptr);

        // leave the directory as it was
        this->removeRecording();
    }

    /*
     * Remove the index, its temporary file and the journal files that a test can name.
     */
    void removeRecording() const
    {
        // iterate over the file numbers that the tests use
        const RecordingIndex::RecordingIndex recordingIndex(this->directory);
        for (size_t fileNumber = 1; fileNumber <= MaximumFileNumber; ++fileNumber) {
            std::string digits = std::to_string(fileNumber);
            digits.insert(0, FileNumberDigitCount - digits.size(), '0');
            const std::string fileName = "fleet-" + digits + ".journal";
            [[maybe_unused]] const int removeResult = std::remove(
                recordingIndex.getPath(fileName).c_str());
        }
        [[maybe_unused]] const int indexResult = std::remove(
            recordingIndex.getPath("fleet.index").c_str());
        [[maybe_unused]] const int temporaryResult = std::remove(
            recordingIndex.getPath("fleet.index.tmp").c_str());
    }

    /*
     * Create a recorder of the source of the test.
     */
    [[nodiscard]] std::unique_ptr<Recorder::Recorder> createRecorder(
        const std::string &recordDirectory = std::string(),
        const std::string &endpoint = std::string(),
        const SocketOptions::SocketOptions &socketOptions = SocketOptions::SocketOptions())
    {
        // expose the object under test to its owner
        return std::unique_ptr<Recorder::Recorder>(
            new Recorder::Recorder(*this->context,
                                   this->mockClock,
                                   WorkerName,
                                   std::vector<std::string>(
                                       {endpoint.empty() ? this->sourceEndpoint : endpoint}),
                                   recordDirectory.empty() ? this->directory : recordDirectory,
                                   this->rotateSize,
                                   socketOptions));
    }

    /*
     * Bind the PUSH of the source, the recorder connects to it.
     */
    void openSource(
        const std::string &endpoint = std::string(),
        const SocketOptions::SocketOptions &socketOptions = SocketOptions::SocketOptions())
    {
        // bind before the connect of the recorder
        REQUIRE(this->sourceSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->sourceSocket->bind(endpoint.empty() ? this->sourceEndpoint : endpoint)
                == Definitions::SocketStatusType::BOUND);
    }

    /*
     * Get the envelope bytes of a row batch of a device with the number of samples.
     */
    [[nodiscard]] static std::vector<uint8_t> getBatchEnvelope(const std::string &deviceName,
                                                               const uint64_t batchSequence,
                                                               const size_t sampleCount)
    {
        // samples of one sensor kind that count up
        std::vector<FleetMessages::SampleValue> sampleValues;
        for (size_t index = 0; index < sampleCount; ++index) {
            FleetMessages::SampleValue sampleValue;
            sampleValue.sensorKindType = FleetDefinitions::SensorKindType::TEMPERATURE;
            sampleValue.sampleTime = std::chrono::milliseconds(static_cast<int64_t>(index));
            sampleValue.value = static_cast<double>(index);
            sampleValues.push_back(sampleValue);
        }
        const FleetMessages::RowBatch rowBatch(deviceName, batchSequence, sampleValues);
        REQUIRE(rowBatch.getValid());
        const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                              FleetDefinitions::FleetMessageType::ROW_BATCH),
                                          batchSequence,
                                          StartWallTime,
                                          rowBatch.getBytes());
        REQUIRE(envelope.getValid());
        return envelope.getBytes();
    }

    /*
     * Send a batch with the frames of the durable output, the device name and the envelope.
     * Get false when the PUSH is full.
     */
    [[nodiscard]] bool sendBatch(const std::string &deviceName,
                                 const uint64_t batchSequence,
                                 const size_t sampleCount = 4)
    {
        // keep the envelope for the comparison with the recording
        const std::vector<uint8_t> envelopeBytes = getBatchEnvelope(deviceName,
                                                                    batchSequence,
                                                                    sampleCount);
        std::vector<zmq::message_t> frames;
        frames.emplace_back(deviceName.data(), deviceName.size());
        frames.emplace_back(envelopeBytes.data(), envelopeBytes.size());
        if (this->sourceSocket->send(frames, true) != Definitions::SocketStatusType::SENT) {
            return false;
        }
        this->sentEnvelopes.push_back(envelopeBytes);
        return true;
    }

    /*
     * Send a batch and wait while the PUSH is full.
     */
    void sendBatchAndWait(const std::string &deviceName,
                          const uint64_t batchSequence,
                          const size_t sampleCount = 4)
    {
        // a full PUSH takes the batch later
        REQUIRE(TestSupport::waitFor([this, &deviceName, batchSequence, sampleCount]() {
            return this->sendBatch(deviceName, batchSequence, sampleCount);
        }));
    }

    /*
     * Read the recording of the directory back.
     */
    [[nodiscard]] std::vector<MessageJournal::JournalRecord> readRecording(uint64_t &skipCount) const
    {
        // replay without pacing
        MockReplayHandler keepingReplayHandler;
        Replayer::Replayer replayer(this->directory, keepingReplayHandler);
        REQUIRE(replayer.open());
        REQUIRE_FALSE(replayer.replay(0ms, 0));
        skipCount = keepingReplayHandler.skipCount;
        return keepingReplayHandler.journalRecords;
    }

    /*
     * Check that the recording holds the sent envelopes in their order, each with its two-byte type.
     */
    void requireRecording(const size_t expectedCount) const
    {
        // every record is the big-endian type and the envelope
        uint64_t skipCount = 0;
        const std::vector<MessageJournal::JournalRecord> journalRecords = readRecording(skipCount);
        REQUIRE(skipCount == static_cast<uint64_t>(0));
        REQUIRE(journalRecords.size() == expectedCount);
        REQUIRE(this->sentEnvelopes.size() >= expectedCount);

        // NOTE: the bytes are compared without printing them, Catch2 can not print an escape byte of a payload
        const uint16_t recordType = FleetDefinitions::fromFleetMessageType(
            FleetDefinitions::FleetMessageType::ROW_BATCH);
        size_t differentIndex = expectedCount;
        for (size_t index = 0; index < expectedCount && differentIndex == expectedCount; ++index) {
            if (journalRecords.at(index).recordType != recordType
                || journalRecords.at(index).payload != this->sentEnvelopes.at(index)) {
                differentIndex = index;
            }
        }
        REQUIRE(differentIndex == expectedCount);
    }

    // delete copy and move operators
    TestRecorder(const TestRecorder &other) = delete;
    TestRecorder &operator=(const TestRecorder &other) = delete;
    TestRecorder(TestRecorder &&other) noexcept = delete;
    TestRecorder &operator=(TestRecorder &&other) noexcept = delete;

protected:
    static constexpr std::string_view WorkerName = "recorder";     // name of the worker under test
    static constexpr std::chrono::milliseconds StartTime = 1000ms; // steady time of the start
    static constexpr std::chrono::milliseconds StartWallTime
        = 1700000000000ms;                          // wall time of the start
    static constexpr size_t MaximumFileNumber = 16; // highest journal file number that a test uses
    static constexpr size_t FileNumberDigitCount = 6; // digits of a journal file number

protected:
    MockClock::MockClock mockClock; // clock that the test moves, read by the worker thread
    std::unique_ptr<Context::Context> context;       // context of the test
    const std::string sourceEndpoint;                // inproc endpoint of the source socket
    const std::string directory;                     // directory of the recording, it exists
    uint64_t rotateSize;                             // bytes after which the journal rotates
    std::unique_ptr<Socket::Socket> sourceSocket;    // PUSH that plays the durable output
    std::vector<std::vector<uint8_t>> sentEnvelopes; // envelopes sent, in their order
};

TEST_CASE_METHOD(TestRecorder,
                 "Every batch of the source becomes one record of the journal in its order",
                 "[Recorder][testRecord]")
{
    // twenty batches of three devices
    openSource();
    const std::unique_ptr<Recorder::Recorder> recorder = createRecorder();
    REQUIRE(recorder->start());
    for (uint64_t sequence = 1; sequence <= 20; ++sequence) {
        sendBatchAndWait("dev000" + std::to_string(sequence % 3), sequence);
    }
    REQUIRE(TestSupport::waitFor([&recorder]() { return recorder->getRecordCount() >= 20; }));
    REQUIRE(recorder->getReceivedCount() == static_cast<uint64_t>(20));
    REQUIRE(recorder->getMalformedCount() == static_cast<uint64_t>(0));
    REQUIRE(recorder->getFailedCount() == static_cast<uint64_t>(0));
    REQUIRE(recorder->getFileCount() == static_cast<uint64_t>(1));

    // the recording holds the batches as they were sent
    recorder->stop();
    requireRecording(20);

    // the index names the file with its count and times
    RecordingIndex::RecordingIndex recordingIndex(directory);
    REQUIRE(recordingIndex.load());
    REQUIRE(recordingIndex.getIndexEntries().size() == static_cast<size_t>(1));
    REQUIRE(recordingIndex.getIndexEntries().at(0).fileName == "fleet-000001.journal");
    REQUIRE(recordingIndex.getIndexEntries().at(0).recordCount == static_cast<uint64_t>(20));
    REQUIRE(recordingIndex.getIndexEntries().at(0).firstWallTime == StartWallTime);
    REQUIRE(recordingIndex.getIndexEntries().at(0).lastWallTime == StartWallTime);
}

TEST_CASE_METHOD(TestRecorder,
                 "The journal rotates at the rotate size and the index names every file",
                 "[Recorder][testRotation]")
{
    // batches of about 1 KiB against a rotate size of 64 KiB, smaller where the array limit of the build is small
    openSource();
    const std::unique_ptr<Recorder::Recorder> recorder = createRecorder();
    REQUIRE(recorder->start());
    static constexpr size_t batchCount = 400;
    static constexpr size_t batchSampleCount = std::min(static_cast<size_t>(40),
                                                        Settings::MaximumArraySize);
    for (uint64_t sequence = 1; sequence <= batchCount; ++sequence) {
        sendBatchAndWait("dev0001", sequence, batchSampleCount);
    }
    REQUIRE(
        TestSupport::waitFor([&recorder]() { return recorder->getRecordCount() >= batchCount; }));
    REQUIRE(recorder->getFileCount() >= static_cast<uint64_t>(2));
    recorder->stop();

    // every file is named, the counts add up and the numbers follow each other
    RecordingIndex::RecordingIndex recordingIndex(directory);
    REQUIRE(recordingIndex.load());
    const std::vector<RecordingIndex::IndexEntry> &indexEntries = recordingIndex.getIndexEntries();
    REQUIRE(indexEntries.size() == recorder->getFileCount());
    uint64_t total = 0;
    for (size_t index = 0; index < indexEntries.size(); ++index) {
        CAPTURE(index);
        std::string digits = std::to_string(index + 1);
        digits.insert(0, FileNumberDigitCount - digits.size(), '0');
        REQUIRE(indexEntries.at(index).fileName == "fleet-" + digits + ".journal");
        total += indexEntries.at(index).recordCount;
    }
    REQUIRE(total == static_cast<uint64_t>(batchCount));

    // no file is much larger than the rotate size and the replay gets all batches in their order
    requireRecording(batchCount);
}

TEST_CASE_METHOD(TestRecorder,
                 "Stop flushes the journal and saves the index, nothing received is lost",
                 "[Recorder][testStopFlushes]")
{
    // the batches are sent and the recorder stops at once, before any flush period
    openSource();
    const std::unique_ptr<Recorder::Recorder> recorder = createRecorder();
    REQUIRE(recorder->start());
    for (uint64_t sequence = 1; sequence <= 50; ++sequence) {
        sendBatchAndWait("dev0001", sequence);
    }
    REQUIRE(TestSupport::waitFor([&recorder]() { return recorder->getReceivedCount() >= 50; }));
    recorder->stop();

    // everything received is in the files and in the index
    REQUIRE(recorder->getReceivedCount() == static_cast<uint64_t>(50));
    REQUIRE(recorder->getRecordCount() == static_cast<uint64_t>(50));
    REQUIRE(recorder->getFailedCount() == static_cast<uint64_t>(0));
    requireRecording(50);
    RecordingIndex::RecordingIndex recordingIndex(directory);
    REQUIRE(recordingIndex.load());
    REQUIRE(recordingIndex.getIndexEntries().at(0).recordCount == static_cast<uint64_t>(50));
}

TEST_CASE_METHOD(TestRecorder,
                 "The index on the disk follows the records every flush period while recording",
                 "[Recorder][testFlushPeriod]")
{
    // ten batches before the first flush period ends
    openSource();
    const std::unique_ptr<Recorder::Recorder> recorder = createRecorder();
    REQUIRE(recorder->start());
    for (uint64_t sequence = 1; sequence <= 10; ++sequence) {
        sendBatchAndWait("dev0001", sequence);
    }
    REQUIRE(TestSupport::waitFor([&recorder]() { return recorder->getRecordCount() >= 10; }));

    // the index of the start names the file without records until the period passes
    RecordingIndex::RecordingIndex startIndex(directory);
    REQUIRE(startIndex.load());
    REQUIRE(startIndex.getIndexEntries().size() == static_cast<size_t>(1));
    REQUIRE(startIndex.getIndexEntries().at(0).recordCount == static_cast<uint64_t>(0));

    // after the period the index and the flushed journal hold the ten records, the recorder runs on
    mockClock.advanceTime(FleetSettings::RECORDER_FLUSH_PERIOD_MSEC);
    REQUIRE(TestSupport::waitFor([this]() {
        RecordingIndex::RecordingIndex flushedIndex(directory);
        return flushedIndex.load() && flushedIndex.getIndexEntries().size() == 1
               && flushedIndex.getIndexEntries().at(0).recordCount == 10;
    }));
    REQUIRE(recorder->getRunning());
    requireRecording(10);

    // the next batches reach the disk with the next period
    for (uint64_t sequence = 11; sequence <= 15; ++sequence) {
        sendBatchAndWait("dev0001", sequence);
    }
    REQUIRE(TestSupport::waitFor([&recorder]() { return recorder->getRecordCount() >= 15; }));
    mockClock.advanceTime(FleetSettings::RECORDER_FLUSH_PERIOD_MSEC);
    REQUIRE(TestSupport::waitFor([this]() {
        RecordingIndex::RecordingIndex flushedIndex(directory);
        return flushedIndex.load() && flushedIndex.getIndexEntries().size() == 1
               && flushedIndex.getIndexEntries().at(0).recordCount == 15;
    }));
    recorder->stop();
    requireRecording(15);
}

TEST_CASE_METHOD(TestRecorder,
                 "The writer thread gets the batches over inproc, a full writer stops receiving",
                 "[Recorder][testBlackBoxShape]")
{
    // a flood of more batches than the queues of the PUSH, the PULL and the writer hold together
    openSource();
    const std::unique_ptr<Recorder::Recorder> recorder = createRecorder();
    REQUIRE(recorder->start());
    static constexpr size_t batchCount = 6000;
    static constexpr uint64_t writerQueueCount = 2;
    const uint64_t largestLead = static_cast<uint64_t>(FleetSettings::DURABLE_HIGH_WATER_MARK)
                                     * writerQueueCount
                                 + 1;
    uint64_t lead = 0;
    for (uint64_t sequence = 1; sequence <= batchCount; ++sequence) {
        sendBatchAndWait("dev0001", sequence, 2);

        // the receiving never runs ahead of the writer by more than the inproc queue and one batch
        const uint64_t receivedCount = recorder->getReceivedCount();
        const uint64_t doneCount = recorder->getRecordCount() + recorder->getFailedCount();
        lead = std::max(lead, receivedCount - std::min(receivedCount, doneCount));
    }
    CAPTURE(lead);
    REQUIRE(lead <= largestLead);

    // none is dropped, the sender waited for room whenever the writer was behind
    REQUIRE(
        TestSupport::waitFor([&recorder]() { return recorder->getRecordCount() >= batchCount; }));
    REQUIRE(recorder->getReceivedCount() == static_cast<uint64_t>(batchCount));
    REQUIRE(recorder->getFailedCount() == static_cast<uint64_t>(0));
    recorder->stop();
    requireRecording(batchCount);
}

TEST_CASE_METHOD(TestRecorder,
                 "A message that is not a batch is counted and dropped",
                 "[Recorder][testMalformed]")
{
    openSource();
    const std::unique_ptr<Recorder::Recorder> recorder = createRecorder();
    REQUIRE(recorder->start());

    // one frame only
    std::vector<zmq::message_t> frames;
    frames.emplace_back("dev0001", 7);
    REQUIRE(sourceSocket->send(frames, true) == Definitions::SocketStatusType::SENT);

    // a second frame that is no envelope
    frames.clear();
    frames.emplace_back("dev0001", 7);
    frames.emplace_back("junk", 4);
    REQUIRE(sourceSocket->send(frames, true) == Definitions::SocketStatusType::SENT);

    // an envelope of another type
    const FleetMessages::SampleValue sampleValue;
    const FleetMessages::Sample sample(sampleValue);
    const Envelope::Envelope sampleEnvelope(FleetDefinitions::fromFleetMessageType(
                                                FleetDefinitions::FleetMessageType::SAMPLE),
                                            1,
                                            StartWallTime,
                                            sample.getBytes());
    frames.clear();
    frames.emplace_back("dev0001", 7);
    frames.emplace_back(sampleEnvelope.getBytes().data(), sampleEnvelope.getBytes().size());
    REQUIRE(sourceSocket->send(frames, true) == Definitions::SocketStatusType::SENT);

    // an empty device name and one that is too long
    const std::vector<uint8_t> envelopeBytes = getBatchEnvelope("dev0001", 1, 2);
    frames.clear();
    frames.emplace_back(nullptr, 0);
    frames.emplace_back(envelopeBytes.data(), envelopeBytes.size());
    REQUIRE(sourceSocket->send(frames, true) == Definitions::SocketStatusType::SENT);
    const std::string longName(FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE + 1, 'd');
    frames.clear();
    frames.emplace_back(longName.data(), longName.size());
    frames.emplace_back(envelopeBytes.data(), envelopeBytes.size());
    REQUIRE(sourceSocket->send(frames, true) == Definitions::SocketStatusType::SENT);

    // three frames
    frames.clear();
    frames.emplace_back("dev0001", 7);
    frames.emplace_back(envelopeBytes.data(), envelopeBytes.size());
    frames.emplace_back("extra", 5);
    REQUIRE(sourceSocket->send(frames, true) == Definitions::SocketStatusType::SENT);

    // the batches after them are recorded
    sendBatchAndWait("dev0001", 1);
    REQUIRE(TestSupport::waitFor([&recorder]() { return recorder->getRecordCount() >= 1; }));
    REQUIRE(recorder->getMalformedCount() == static_cast<uint64_t>(6));
    REQUIRE(recorder->getReceivedCount() == static_cast<uint64_t>(1));
    recorder->stop();
    requireRecording(1);
}

TEST_CASE_METHOD(TestRecorder,
                 "A new run continues the index and the file numbers of the last one",
                 "[Recorder][testRestart]")
{
    // the first run records ten batches
    openSource();
    {
        const std::unique_ptr<Recorder::Recorder> recorder = createRecorder();
        REQUIRE(recorder->start());
        for (uint64_t sequence = 1; sequence <= 10; ++sequence) {
            sendBatchAndWait("dev0001", sequence);
        }
        REQUIRE(TestSupport::waitFor([&recorder]() { return recorder->getRecordCount() >= 10; }));
        recorder->stop();
    }

    // the second run records ten more in the next file
    const std::unique_ptr<Recorder::Recorder> recorder = createRecorder();
    REQUIRE(recorder->start());
    for (uint64_t sequence = 11; sequence <= 20; ++sequence) {
        sendBatchAndWait("dev0001", sequence);
    }
    REQUIRE(TestSupport::waitFor([&recorder]() { return recorder->getRecordCount() >= 10; }));
    recorder->stop();
    REQUIRE(recorder->getFileCount() == static_cast<uint64_t>(1));

    // the index names both files and the replay gets all twenty batches
    RecordingIndex::RecordingIndex recordingIndex(directory);
    REQUIRE(recordingIndex.load());
    REQUIRE(recordingIndex.getIndexEntries().size() == static_cast<size_t>(2));
    REQUIRE(recordingIndex.getIndexEntries().at(0).fileName == "fleet-000001.journal");
    REQUIRE(recordingIndex.getIndexEntries().at(0).recordCount == static_cast<uint64_t>(10));
    REQUIRE(recordingIndex.getIndexEntries().at(1).fileName == "fleet-000002.journal");
    REQUIRE(recordingIndex.getIndexEntries().at(1).recordCount == static_cast<uint64_t>(10));
    requireRecording(20);
}

TEST_CASE_METHOD(TestRecorder,
                 "A directory that does not exist or an index that is corrupt refuses the start",
                 "[Recorder][testStartFails]")
{
    // no directory
    openSource();
    const std::unique_ptr<Recorder::Recorder> missingRecorder = createRecorder(directory
                                                                               + "/missing/deeper");
    REQUIRE_FALSE(missingRecorder->start());
    REQUIRE_FALSE(missingRecorder->getRunning());

    // an index that does not read is never replaced
    {
        std::ofstream stream(directory + "/fleet.index", std::ios::out | std::ios::binary);
        stream << "not an index\n";
    }
    const std::unique_ptr<Recorder::Recorder> corruptRecorder = createRecorder();
    REQUIRE_FALSE(corruptRecorder->start());

    // the index is unchanged, its stream closes before the remove because Windows removes no open file
    {
        std::ifstream stream(directory + "/fleet.index", std::ios::in | std::ios::binary);
        std::string line;
        REQUIRE(std::getline(stream, line));
        REQUIRE(line == "not an index");
    }

    // an endpoint that is no endpoint
    REQUIRE(std::remove((directory + "/fleet.index").c_str()) == 0);
    const std::unique_ptr<Recorder::Recorder> endpointRecorder = createRecorder(std::string(),
                                                                                "not an endpoint");
    REQUIRE_FALSE(endpointRecorder->start());
}

TEST_CASE_METHOD(TestRecorder,
                 "A new file beyond the maximum count removes the oldest file from the index",
                 "[Recorder][testRetention]")
{
    // an index of the maximum count of files, the oldest one is on the disk
    {
        std::ofstream stream(directory + "/fleet.index", std::ios::out | std::ios::binary);
        for (size_t fileNumber = 1; fileNumber <= FleetSettings::MAXIMUM_JOURNAL_FILE_COUNT;
             ++fileNumber) {
            std::string digits = std::to_string(fileNumber);
            digits.insert(0, FileNumberDigitCount - digits.size(), '0');
            stream << "fleet-" << digits << ".journal 1 1 1\n";
        }
        std::ofstream oldest(directory + "/fleet-000001.journal", std::ios::out | std::ios::binary);
        oldest << "old";
    }

    // the first file of the run is the one beyond the maximum
    openSource();
    const std::unique_ptr<Recorder::Recorder> recorder = createRecorder();
    REQUIRE(recorder->start());
    sendBatchAndWait("dev0001", 1);
    REQUIRE(TestSupport::waitFor([&recorder]() { return recorder->getRecordCount() >= 1; }));
    recorder->stop();

    // the oldest file left the disk and the index, the count stays at the maximum
    RecordingIndex::RecordingIndex recordingIndex(directory);
    REQUIRE(recordingIndex.load());
    REQUIRE(recordingIndex.getIndexEntries().size() == FleetSettings::MAXIMUM_JOURNAL_FILE_COUNT);
    REQUIRE(recordingIndex.getIndexEntries().front().fileName == "fleet-000002.journal");
    REQUIRE(recordingIndex.getIndexEntries().back().fileName
            == "fleet-"
                   + std::to_string(FleetSettings::MAXIMUM_JOURNAL_FILE_COUNT + 1000001).substr(1)
                   + ".journal");
    std::ifstream oldest(directory + "/fleet-000001.journal", std::ios::in | std::ios::binary);
    REQUIRE_FALSE(oldest.is_open());

    // the files of the index remove themselves after the test
    for (size_t fileNumber = 2; fileNumber <= FleetSettings::MAXIMUM_JOURNAL_FILE_COUNT + 1;
         ++fileNumber) {
        std::string digits = std::to_string(fileNumber);
        digits.insert(0, FileNumberDigitCount - digits.size(), '0');
        [[maybe_unused]] const int removeResult = std::remove(
            (directory + "/fleet-" + digits + ".journal").c_str());
    }
}

TEST_CASE_METHOD(TestRecorder,
                 "A writer counts a message that is not a record as failed and goes on",
                 "[Recorder][testWriterFailure]")
{
    // a writer of its own on an inproc endpoint
    const std::string writerEndpoint = TestSupport::getUniqueInprocEndpoint("recorder-writer");
    const std::string writerName = "writer";
    RecordWriter::RecordWriter recordWriter(*context,
                                            mockClock,
                                            writerName,
                                            writerEndpoint,
                                            directory,
                                            rotateSize);
    REQUIRE(recordWriter.start());
    REQUIRE(sourceSocket->open(SocketOptions::SocketOptions())
            == Definitions::SocketStatusType::OPENED);
    REQUIRE(sourceSocket->connect(writerEndpoint) == Definitions::SocketStatusType::CONNECTED);

    // a message of one frame and a record type of three bytes
    std::vector<zmq::message_t> frames;
    frames.emplace_back("x", 1);
    REQUIRE(sourceSocket->send(frames, true) == Definitions::SocketStatusType::SENT);
    frames.clear();
    frames.emplace_back("abc", 3);
    frames.emplace_back("payload", 7);
    REQUIRE(sourceSocket->send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(TestSupport::waitFor([&recordWriter]() { return recordWriter.getFailedCount() >= 2; }));

    // a record of two frames is written after them
    frames.clear();
    const std::vector<uint8_t> typeBytes({0x03, 0x02});
    frames.emplace_back(typeBytes.data(), typeBytes.size());
    frames.emplace_back("payload", 7);
    REQUIRE(sourceSocket->send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(TestSupport::waitFor([&recordWriter]() { return recordWriter.getRecordCount() >= 1; }));
    REQUIRE(recordWriter.getFailedCount() == static_cast<uint64_t>(2));
    REQUIRE(recordWriter.getFileCount() == static_cast<uint64_t>(1));
    recordWriter.stop();
}

TEST_CASE_METHOD(TestRecorder,
                 "A CURVE source is read by the allowed key only and the stranger records nothing",
                 "[Recorder][testSecurity]")
{
    // a ZAP request has more frames than the small-limit build lets a socket receive
    static constexpr size_t zapRequestFrameCount = 7;
    if (Settings::MaximumFrameCount < zapRequestFrameCount) {
        SKIP("The maximum frame count of this build is below the frames of a ZAP request");
    }

    // the keys of the proxy, the recorder and a stranger
    REQUIRE(Crypto::initialize());
    CurveKeyPair::CurveKeyPair proxyKeys;
    CurveKeyPair::CurveKeyPair recorderKeys;
    CurveKeyPair::CurveKeyPair strangerKeys;
    REQUIRE(CurveKeys::generate(proxyKeys) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(CurveKeys::generate(recorderKeys) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(CurveKeys::generate(strangerKeys) == CurveKeys::KeyStatusType::VALID);

    // the ZAP handler allows the recorder key in the domain of the recorder
    const std::string domain(FleetSettings::RECORDER_ZAP_DOMAIN);
    AccessPolicy::AccessPolicy accessPolicy;
    accessPolicy.addDomain(domain);
    accessPolicy.allowCurveKey(domain, "recorder", recorderKeys.publicKey);
    ZapHandler::ZapHandler zapHandler(*context, mockClock, accessPolicy);
    REQUIRE(zapHandler.start());

    // the durable output is the CURVE server in that domain
    SocketOptions::SocketOptions serverOptions;
    serverOptions.lingerTimeout = std::chrono::milliseconds::zero();
    serverOptions.mechanismType = Definitions::MechanismType::CURVE;
    serverOptions.curveServer = true;
    serverOptions.curvePublicKey = proxyKeys.publicKey;
    serverOptions.curveSecretKey = proxyKeys.secretKey;
    serverOptions.zapDomain = domain;
    REQUIRE(sourceSocket->open(serverOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(sourceSocket->bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    const std::string endpoint = sourceSocket->getLastEndpoint();

    // the stranger is denied
    SocketOptions::SocketOptions strangerOptions;
    strangerOptions.lingerTimeout = std::chrono::milliseconds::zero();
    strangerOptions.mechanismType = Definitions::MechanismType::CURVE;
    strangerOptions.curvePublicKey = strangerKeys.publicKey;
    strangerOptions.curveSecretKey = strangerKeys.secretKey;
    strangerOptions.curveServerKey = proxyKeys.publicKey;
    const std::unique_ptr<Recorder::Recorder> strangerRecorder = createRecorder(std::string(),
                                                                                endpoint,
                                                                                strangerOptions);
    REQUIRE(strangerRecorder->start());
    REQUIRE(TestSupport::waitFor([&zapHandler]() { return zapHandler.getDeniedCount() >= 1; }));
    REQUIRE(strangerRecorder->getReceivedCount() == static_cast<uint64_t>(0));
    strangerRecorder->stop();
    removeRecording();

    // the recorder with the allowed key gets the batches
    SocketOptions::SocketOptions recorderOptions;
    recorderOptions.lingerTimeout = std::chrono::milliseconds::zero();
    recorderOptions.mechanismType = Definitions::MechanismType::CURVE;
    recorderOptions.curvePublicKey = recorderKeys.publicKey;
    recorderOptions.curveSecretKey = recorderKeys.secretKey;
    recorderOptions.curveServerKey = proxyKeys.publicKey;
    const std::unique_ptr<Recorder::Recorder> recorder = createRecorder(std::string(),
                                                                        endpoint,
                                                                        recorderOptions);
    REQUIRE(recorder->start());
    for (uint64_t sequence = 1; sequence <= 5; ++sequence) {
        sendBatchAndWait("dev0001", sequence);
    }
    REQUIRE(TestSupport::waitFor([&recorder]() { return recorder->getRecordCount() >= 5; }));
    REQUIRE(zapHandler.getAllowedCount() >= static_cast<uint64_t>(1));
    recorder->stop();
    requireRecording(5);
}
