#include "../include/Subscriber.h"

#include <algorithm>

#include "../../message/include/Envelope.h"

namespace netcom::Subscriber {

Subscriber::Subscriber(Context::Context &context,
                       SubscriberHandler::SubscriberHandler &subscriberHandler,
                       const std::string_view name,
                       const bool conflated)
    : subscriberHandler(subscriberHandler)
    , conflated(conflated)
    , socket(context, Definitions::SocketType::SUB, name)
    , sequenceTracker()
    , publicationCount(0)
{}

Subscriber::~Subscriber() {}

Definitions::SocketStatusType Subscriber::open(const std::string &endpoint,
                                               const SocketOptions::SocketOptions &socketOptions)
{
    // socket must open
    const Definitions::SocketStatusType openStatusType = this->socket.open(socketOptions);
    if (openStatusType != Definitions::SocketStatusType::OPENED) {
        return openStatusType;
    }

    // socket must connect
    const Definitions::SocketStatusType connectStatusType = this->socket.connect(endpoint);
    if (connectStatusType != Definitions::SocketStatusType::CONNECTED) {
        this->socket.close();
        return connectStatusType;
    }

    // subscriber opened successfully
    return connectStatusType;
}

Definitions::SocketStatusType Subscriber::subscribe(const std::string_view prefix)
{
    // subscribe the socket to the prefix
    return this->socket.subscribe(prefix);
}

Definitions::SocketStatusType Subscriber::unsubscribe(const std::string_view prefix)
{
    // unsubscribe the socket from the prefix
    return this->socket.unsubscribe(prefix);
}

Definitions::MessageStatusType Subscriber::onReceivedMessage(std::vector<zmq::message_t> &frames)
{
    // find the topic and the envelope bytes of the conflated form
    std::string topic;
    const uint8_t *envelopeData = nullptr;
    size_t envelopeSize = 0;
    if (this->conflated) {
        // publication must be one frame of topic, separator and envelope
        if (frames.size() != 1) {
            return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        }
        const uint8_t *data = frames.at(0).data<uint8_t>();
        const uint8_t *end = data + frames.at(0).size();
        const uint8_t *separator = std::find(data, end, Definitions::PUBLICATION_TOPIC_SEPARATOR);
        if (separator == end) {
            return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        }
        topic.assign(data, separator);
        envelopeData = separator + 1;
        envelopeSize = static_cast<size_t>(end - envelopeData);
    }

    // find the topic and the envelope bytes of the plain form
    else {
        // publication must be a topic frame and an envelope frame
        if (frames.size() != 2) {
            return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        }
        topic.assign(frames.at(0).data<uint8_t>(),
                     frames.at(0).data<uint8_t>() + frames.at(0).size());
        envelopeData = frames.at(1).data<uint8_t>();
        envelopeSize = frames.at(1).size();
    }

    // envelope must decode
    Envelope::Envelope envelope;
    const Definitions::MessageStatusType messageStatusType = Envelope::readEnvelope(envelopeData,
                                                                                    envelopeSize,
                                                                                    envelope);
    if (messageStatusType != Definitions::MessageStatusType::DECODED) {
        return messageStatusType;
    }

    // request id must be a sequence from 1
    if (envelope.getRequestId() == 0) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // track the sequence of the topic
    SequenceTracker::SequenceGap sequenceGap;
    const SequenceTracker::SequenceStatusType sequenceStatusType
        = this->sequenceTracker.track(topic, envelope.getRequestId(), sequenceGap);

    // drop a duplicate
    if (sequenceStatusType == SequenceTracker::SequenceStatusType::DUPLICATE
        || sequenceStatusType == SequenceTracker::SequenceStatusType::UNKNOWN) {
        return Definitions::MessageStatusType::DECODED;
    }

    // notify listeners about the missing publications
    if (sequenceStatusType == SequenceTracker::SequenceStatusType::GAP) {
        this->subscriberHandler.onReceivedGap(topic,
                                              sequenceGap.firstMissing,
                                              sequenceGap.lastMissing);
    }

    // notify listeners about the publication
    ++this->publicationCount;
    this->subscriberHandler.onReceivedPublication(topic, envelope);

    // publication handled successfully
    return Definitions::MessageStatusType::DECODED;
}

void Subscriber::close()
{
    // close the socket
    this->socket.close();
}

Socket::Socket &Subscriber::getSocket()
{
    // expose the socket
    return this->socket;
}

uint64_t Subscriber::getPublicationCount() const
{
    // expose the publications
    return this->publicationCount;
}

const SequenceTracker::SequenceTracker &Subscriber::getSequenceTracker() const
{
    // expose the tracker
    return this->sequenceTracker;
}

} // namespace netcom::Subscriber
