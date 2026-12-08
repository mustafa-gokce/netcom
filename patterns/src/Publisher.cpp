#include "../include/Publisher.h"

#include "../../core/include/Utils.h"
#include "../../message/include/Envelope.h"

namespace netcom::Publisher {

Publisher::Publisher(Context::Context &context,
                     const Clock::Clock &clock,
                     const std::string_view name,
                     const Definitions::SocketType socketType,
                     const bool conflated)
    : clock(clock)
    , conflated(conflated)
    , socket(context, socketType, name)
    , sequences()
    , subscriptionCount(0)
{}

Publisher::~Publisher() {}

Definitions::SocketStatusType Publisher::open(const std::string &endpoint,
                                              const SocketOptions::SocketOptions &socketOptions)
{
    // socket must be a PUB or an XPUB
    const Definitions::SocketType socketType = this->socket.getSocketType();
    if (socketType != Definitions::SocketType::PUB && socketType != Definitions::SocketType::XPUB) {
        // warn the user
        const std::string warningMessage = "Publisher " + this->socket.getName()
                                           + " needs a PUB or an XPUB socket";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::WRONG_STATE;
    }

    // conflate the socket of a conflated publisher
    SocketOptions::SocketOptions publisherOptions = socketOptions;
    if (this->conflated) {
        publisherOptions.conflate = true;
    }

    // socket must open
    const Definitions::SocketStatusType openStatusType = this->socket.open(publisherOptions);
    if (openStatusType != Definitions::SocketStatusType::OPENED) {
        return openStatusType;
    }

    // forget the subscriptions of the earlier socket
    this->subscriptionCount = 0;

    // socket must bind
    const Definitions::SocketStatusType bindStatusType = this->socket.bind(endpoint);
    if (bindStatusType != Definitions::SocketStatusType::BOUND) {
        this->socket.close();
        return bindStatusType;
    }

    // publisher opened successfully
    return bindStatusType;
}

Definitions::SocketStatusType Publisher::publish(const std::string &topic,
                                                 const uint16_t messageType,
                                                 const std::vector<uint8_t> &body)
{
    // socket must be open
    if (!this->socket.getOpened()) {
        return Definitions::SocketStatusType::NOT_OPENED;
    }

    // calling thread must own the socket
    if (this->socket.getHandle() == nullptr) {
        return Definitions::SocketStatusType::WRONG_THREAD;
    }

    // topic of a conflated publication must hold no zero byte
    if (this->conflated
        && topic.find(static_cast<char>(Definitions::PUBLICATION_TOPIC_SEPARATOR))
               != std::string::npos) {
        // warn the user
        const std::string warningMessage = "Publisher " + this->socket.getName()
                                           + " refused a topic with a zero byte";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::WRONG_STATE;
    }

    // find the next sequence of the topic
    uint64_t sequence = 1;
    const std::map<std::string, uint64_t>::const_iterator &iterator = this->sequences.find(topic);
    if (iterator != this->sequences.cend()) {
        sequence = iterator->second + 1;
    }

    // envelope must carry the sequence as its request id
    const Envelope::Envelope envelope(messageType, sequence, this->clock.getWallTime(), body);
    if (!envelope.getValid()) {
        // warn the user
        const std::string warningMessage = "Publisher " + this->socket.getName()
                                           + " can not build the envelope of topic " + topic;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return Definitions::SocketStatusType::SEND_FAILED;
    }

    // build the frames of the conflated or the plain form
    const std::vector<uint8_t> &envelopeBytes = envelope.getBytes();
    std::vector<zmq::message_t> frames;
    if (this->conflated) {
        std::vector<uint8_t> singleFrame(topic.cbegin(), topic.cend());
        singleFrame.push_back(Definitions::PUBLICATION_TOPIC_SEPARATOR);
        singleFrame.insert(singleFrame.end(), envelopeBytes.cbegin(), envelopeBytes.cend());
        frames.emplace_back(singleFrame.data(), singleFrame.size());
    } else {
        frames.emplace_back(topic.data(), topic.size());
        frames.emplace_back(envelopeBytes.data(), envelopeBytes.size());
    }

    // frames must be sent without waiting
    const Definitions::SocketStatusType sendStatusType = this->socket.send(frames, true);
    if (sendStatusType != Definitions::SocketStatusType::SENT) {
        return sendStatusType;
    }

    // keep track of the sequence of the topic
    this->sequences[topic] = sequence;

    // publication sent successfully
    return sendStatusType;
}

void Publisher::onReceivedMessage(std::vector<zmq::message_t> &frames)
{
    // socket must be an XPUB
    if (this->socket.getSocketType() != Definitions::SocketType::XPUB) {
        return;
    }

    // message must be one frame of a flag byte and a prefix
    if (frames.size() != 1 || frames.at(0).empty()) {
        return;
    }

    // count the subscription or the unsubscription
    static constexpr uint8_t subscribeFlag = 1;
    static constexpr uint8_t unsubscribeFlag = 0;
    const uint8_t flag = *frames.at(0).data<uint8_t>();
    if (flag == subscribeFlag) {
        ++this->subscriptionCount;
    } else if (flag == unsubscribeFlag && this->subscriptionCount > 0) {
        --this->subscriptionCount;
    }
}

void Publisher::close()
{
    // close the socket
    this->socket.close();
}

Socket::Socket &Publisher::getSocket()
{
    // expose the socket
    return this->socket;
}

std::string Publisher::getEndpoint() const
{
    // expose the bound endpoint
    return this->socket.getLastEndpoint();
}

uint64_t Publisher::getSequence(const std::string &topic) const
{
    // topic must be known
    const std::map<std::string, uint64_t>::const_iterator &iterator = this->sequences.find(topic);
    if (iterator == this->sequences.cend()) {
        return 0;
    }

    // expose the sequence
    return iterator->second;
}

uint64_t Publisher::getSubscriptionCount() const
{
    // expose the subscriptions
    return this->subscriptionCount;
}

} // namespace netcom::Publisher
