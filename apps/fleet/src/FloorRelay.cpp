#include "../include/FloorRelay.h"

#include <algorithm>
#include <limits>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Utils.h"
#include "../../../security/include/Crypto.h"

namespace netcom::FloorRelay {

namespace {

/*
 * Get the bytes that a record tag covers: the topic size in two bytes of network order, the topic and the envelope.
 * Get false for a topic above 65535 bytes.
 */
[[nodiscard]] bool getAuthenticatedBytes(const zmq::message_t &topicFrame,
                                         const zmq::message_t &envelopeFrame,
                                         std::vector<uint8_t> &authenticatedBytes)
{
    // topic size must fit two bytes
    if (topicFrame.size() > std::numeric_limits<uint16_t>::max()) {
        return false;
    }

    // the size, then the bytes of both frames
    authenticatedBytes.clear();
    authenticatedBytes.reserve(2 + topicFrame.size() + envelopeFrame.size());
    authenticatedBytes.push_back(static_cast<uint8_t>(topicFrame.size() >> 8));
    authenticatedBytes.push_back(static_cast<uint8_t>(topicFrame.size() & 0xFF));
    authenticatedBytes.insert(authenticatedBytes.end(),
                              topicFrame.data<uint8_t>(),
                              topicFrame.data<uint8_t>() + topicFrame.size());
    authenticatedBytes.insert(authenticatedBytes.end(),
                              envelopeFrame.data<uint8_t>(),
                              envelopeFrame.data<uint8_t>() + envelopeFrame.size());
    return true;
}

} // namespace

bool getRecordTag(const zmq::message_t &topicFrame,
                  const zmq::message_t &envelopeFrame,
                  const std::vector<uint8_t> &floorKey,
                  std::vector<uint8_t> &tag)
{
    // the authenticator of the covered bytes, Crypto refuses a key of another size
    std::vector<uint8_t> authenticatedBytes;
    return getAuthenticatedBytes(topicFrame, envelopeFrame, authenticatedBytes)
           && Crypto::getAuthenticator(authenticatedBytes.data(),
                                       authenticatedBytes.size(),
                                       floorKey,
                                       tag);
}

bool getRecordTagValid(const zmq::message_t &topicFrame,
                       const zmq::message_t &envelopeFrame,
                       const std::vector<uint8_t> &floorKey,
                       const zmq::message_t &tagFrame)
{
    // tag must have the size of an authenticator
    if (tagFrame.size() != Definitions::AUTHENTICATOR_SIZE) {
        return false;
    }

    // verify in constant time through Crypto
    std::vector<uint8_t> authenticatedBytes;
    const std::vector<uint8_t> tag(tagFrame.data<uint8_t>(),
                                   tagFrame.data<uint8_t>() + tagFrame.size());
    return getAuthenticatedBytes(topicFrame, envelopeFrame, authenticatedBytes)
           && Crypto::getAuthenticatorValid(authenticatedBytes.data(),
                                            authenticatedBytes.size(),
                                            floorKey,
                                            tag);
}

FloorRelay::FloorRelay(Context::Context &context,
                       const Clock::Clock &clock,
                       const std::string_view name,
                       const FloorRelayConfiguration &floorRelayConfiguration)
    : GenericWorker::GenericWorker(context, clock, name)
    , floorRelayConfiguration(floorRelayConfiguration)
    , upstreamSocket(context, Definitions::SocketType::SUB, std::string(name) + ".upstream")
    , floorSocket(context, Definitions::SocketType::PUB, std::string(name) + ".floor")
    , upstreamIndex(0)
    , statisticsMutex()
    , floorRelayStatistics()
{}

FloorRelay::~FloorRelay()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

FloorRelayStatistics FloorRelay::getFloorRelayStatistics() const
{
    // expose a copy of the counters
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->floorRelayStatistics;
}

bool FloorRelay::openSockets(Reactor::Reactor &reactor)
{
    // configuration must name a public prefix and hold a key of an authenticator
    if (this->floorRelayConfiguration.publicPrefixes.empty()
        || this->floorRelayConfiguration.floorKey.size() != Definitions::AUTHENTICATION_KEY_SIZE) {
        // warn the user
        Utils::logWarning("The floor relay needs a public prefix and a floor key of 32 bytes");

        // do not proceed further
        return false;
    }

    // notify the user
    const std::string startingDebugMessage = "Starting the FloorRelay on "
                                             + this->floorRelayConfiguration.floorEndpoint;
    Utils::logDebug(startingDebugMessage);

    // the subscriber takes the public prefixes of the proxy only, with the queue of a dashboard
    SocketOptions::SocketOptions upstreamSocketOptions = this->floorRelayConfiguration
                                                             .upstreamSocketOptions;
    upstreamSocketOptions.receiveHighWaterMark = FleetSettings::DASHBOARD_RECEIVE_HIGH_WATER_MARK;
    if (this->upstreamSocket.open(upstreamSocketOptions) != Definitions::SocketStatusType::OPENED
        || this->upstreamSocket.connect(this->floorRelayConfiguration.upstreamEndpoint)
               != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }
    const bool subscribed = std::all_of(this->floorRelayConfiguration.publicPrefixes.cbegin(),
                                        this->floorRelayConfiguration.publicPrefixes.cend(),
                                        [this](const std::string &prefix) {
                                            return this->upstreamSocket.subscribe(prefix)
                                                   == Definitions::SocketStatusType::OPENED;
                                        });
    if (!subscribed) {
        return false;
    }

    // the floor PUB sends at the rate of the floor with the queue of the public XPUB, a connect of epgm joins the group
    SocketOptions::SocketOptions floorSocketOptions;
    floorSocketOptions.rate = this->floorRelayConfiguration.rate;
    floorSocketOptions.sendHighWaterMark = FleetSettings::PUBLIC_SEND_HIGH_WATER_MARK;
    if (this->floorSocket.open(floorSocketOptions) != Definitions::SocketStatusType::OPENED
        || this->floorSocket.connect(this->floorRelayConfiguration.floorEndpoint)
               != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // watch the subscriber, the PUB only sends
    this->upstreamIndex = reactor.addSocket(this->upstreamSocket);

    // notify the user
    const std::string startedDebugMessage = "Started the FloorRelay on "
                                            + this->floorRelayConfiguration.floorEndpoint;
    Utils::logDebug(startedDebugMessage);

    // sockets opened successfully
    return true;
}

void FloorRelay::closeSockets()
{
    // close the sockets in the thread that owns them
    this->floorSocket.close();
    this->upstreamSocket.close();

    // notify the user
    const std::string closedDebugMessage = "Closed the FloorRelay on "
                                           + this->floorRelayConfiguration.floorEndpoint;
    Utils::logDebug(closedDebugMessage);
}

void FloorRelay::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // message must be a publication of the proxy
    if (socketIndex != this->upstreamIndex) {
        return;
    }
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->floorRelayStatistics.receivedCount;
    }

    // publication must be a topic and an envelope, the tag follows them
    std::vector<uint8_t> tag;
    const bool signedRecord = frames.size() == 2
                              && getRecordTag(frames.at(0),
                                              frames.at(1),
                                              this->floorRelayConfiguration.floorKey,
                                              tag);
    if (signedRecord) {
        frames.emplace_back(tag.data(), tag.size());
    }

    // send the record once for every panel of the group
    const bool sent = signedRecord
                      && this->floorSocket.send(frames, true)
                             == Definitions::SocketStatusType::SENT;
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    if (sent) {
        ++this->floorRelayStatistics.relayedCount;
    } else {
        ++this->floorRelayStatistics.droppedCount;
    }
}

void FloorRelay::maintain([[maybe_unused]] const std::chrono::milliseconds currentTime) {}

} // namespace netcom::FloorRelay
