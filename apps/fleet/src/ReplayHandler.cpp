#include "../include/ReplayHandler.h"

#include <algorithm>

#include <zmq.hpp>

#include "../../../core/include/Utils.h"
#include "../../../message/include/Envelope.h"
#include "../include/FleetDefinitions.h"

namespace netcom::ReplayHandler {

ReplayHandler::~ReplayHandler() = default;

ReplaySummary::ReplaySummary(Socket::Socket &publishSocket, const Clock::Clock &clock)
    : ReplayHandler()
    , publishSocket(publishSocket)
    , clock(clock)
    , publishing(false)
    , batchSequences()
    , topicSequences()
    , batchCount(0)
    , sampleCount(0)
    , undecodedCount(0)
    , gapCount(0)
    , repeatedCount(0)
    , publishedCount(0)
    , refusedCount(0)
{}

ReplaySummary::~ReplaySummary() = default;

void ReplaySummary::onReplayedRecord(const MessageJournal::JournalRecord &journalRecord)
{
    // the payload is the envelope of a batch
    Envelope::Envelope envelope;
    if (Envelope::readEnvelope(journalRecord.payload.data(), journalRecord.payload.size(), envelope)
            != Definitions::MessageStatusType::DECODED
        || envelope.getMessageType() != journalRecord.recordType) {
        ++this->undecodedCount;
        return;
    }

    // a row batch
    if (journalRecord.recordType
        == FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::ROW_BATCH)) {
        const FleetMessages::RowBatch rowBatch(envelope.getBody().data(), envelope.getBody().size());
        if (!rowBatch.getValid()) {
            ++this->undecodedCount;
            return;
        }
        this->onBatch(rowBatch.getDeviceName(),
                      rowBatch.getBatchSequence(),
                      rowBatch.getSampleValues());
        return;
    }

    // a column batch
    if (journalRecord.recordType
        == FleetDefinitions::fromFleetMessageType(
            FleetDefinitions::FleetMessageType::COLUMN_BATCH)) {
        const FleetMessages::ColumnBatch columnBatch(envelope.getBody().data(),
                                                     envelope.getBody().size());
        if (!columnBatch.getValid()) {
            ++this->undecodedCount;
            return;
        }
        this->onBatch(columnBatch.getDeviceName(),
                      columnBatch.getBatchSequence(),
                      columnBatch.getSampleValues());
        return;
    }

    // every other record type is no batch
    ++this->undecodedCount;
}

void ReplaySummary::onSkippedBytes(const std::string &fileName,
                                   const uint64_t offset,
                                   const uint64_t byteCount)
{
    // a file of the index that does not open skips no bytes
    if (byteCount == 0) {
        Utils::printLine("skipped the file " + fileName + ", it can not be opened, resumed");
        return;
    }

    // tell the user where the replay resumed
    Utils::printLine("skipped a corrupt record at offset " + std::to_string(offset) + " of "
                     + fileName + ", " + std::to_string(byteCount) + " bytes, resumed");
}

void ReplaySummary::setPublishing(const bool publishing)
{
    // keep the setting
    this->publishing = publishing;
}

uint64_t ReplaySummary::getBatchCount() const
{
    // expose the number of batches
    return this->batchCount;
}

uint64_t ReplaySummary::getSampleCount() const
{
    // expose the number of samples
    return this->sampleCount;
}

uint64_t ReplaySummary::getUndecodedCount() const
{
    // expose the number of records that are no batch
    return this->undecodedCount;
}

uint64_t ReplaySummary::getGapCount() const
{
    // expose the number of missing batches
    return this->gapCount;
}

uint64_t ReplaySummary::getRepeatedCount() const
{
    // expose the number of repeated batches
    return this->repeatedCount;
}

uint64_t ReplaySummary::getPublishedCount() const
{
    // expose the number of published samples
    return this->publishedCount;
}

uint64_t ReplaySummary::getRefusedCount() const
{
    // expose the number of refused samples
    return this->refusedCount;
}

size_t ReplaySummary::getDeviceCount() const
{
    // expose the number of devices
    return this->batchSequences.size();
}

void ReplaySummary::onBatch(const std::string &deviceName,
                            const uint64_t batchSequence,
                            const std::vector<FleetMessages::SampleValue> &sampleValues)
{
    // the sequence of the device grows by one, a larger step misses batches
    ++this->batchCount;
    this->sampleCount += sampleValues.size();
    const std::map<std::string, uint64_t>::iterator &iterator = this->batchSequences.find(
        deviceName);
    if (iterator == this->batchSequences.end()) {
        this->batchSequences.emplace(deviceName, batchSequence);
    } else if (batchSequence > iterator->second) {
        this->gapCount += batchSequence - iterator->second - 1;
        iterator->second = batchSequence;
    } else {
        ++this->repeatedCount;
        iterator->second = batchSequence;
    }

    // the samples go out as live samples when the replay publishes
    if (!this->publishing) {
        return;
    }
    std::for_each(
        sampleValues.cbegin(),
        sampleValues.cend(),
        [this, &deviceName](const FleetMessages::SampleValue &sampleValue) {
            // topic, sequence of the topic and envelope of the sample
            const std::string topic = FleetDefinitions::getTopic(deviceName,
                                                                 sampleValue.sensorKindType);
            const uint64_t topicSequence = ++this->topicSequences[topic];
            const FleetMessages::Sample sample(sampleValue);
            const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                                  FleetDefinitions::FleetMessageType::SAMPLE),
                                              topicSequence,
                                              this->clock.getWallTime(),
                                              sample.getBytes());

            // send both frames without waiting
            std::vector<zmq::message_t> frames;
            frames.emplace_back(topic.data(), topic.size());
            frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
            if (!sample.getValid() || !envelope.getValid()
                || this->publishSocket.send(frames, true) != Definitions::SocketStatusType::SENT) {
                ++this->refusedCount;
                return;
            }
            ++this->publishedCount;
        });
}

} // namespace netcom::ReplayHandler
