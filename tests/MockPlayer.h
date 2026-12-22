#ifndef NETCOM_MOCK_PLAYER_H
#define NETCOM_MOCK_PLAYER_H

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>
#include <zmq.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaMessages.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

namespace netcom::MockPlayer {

class MockPlayer final
{
public:
    /*
     * Player of the tests: a DEALER whose joins carry its session id, with the messages it received.
     * Two players of the same number are two connections of one session.
     */
    explicit MockPlayer(Context::Context &context, const uint8_t number)
        : sessionId(ArenaSettings::SESSION_ID_SIZE, number)
        , sentWallTime(1700000000000)
        , socket(context, Definitions::SocketType::DEALER, "mock player " + std::to_string(number))
        , received()
        , nextRequestId(1)
        , snapshotTick(0)
        , acknowledgedSequence(0)
        , keyframeCount(0)
        , deltaCount(0)
        , keyframeStates()
    {}
    ~MockPlayer() = default;

    // delete copy constructor and copy assignment operator
    MockPlayer(const MockPlayer &) = delete;
    MockPlayer &operator=(const MockPlayer &) = delete;

    // delete move constructor and move assignment operator
    MockPlayer(MockPlayer &&) = delete;
    MockPlayer &operator=(MockPlayer &&) = delete;

public:
    /*
     * Open the DEALER and connect it, CURVE when a server key is given, with a receive queue of the size.
     */
    [[nodiscard]] bool open(const std::string &endpoint,
                            const std::string &serverKey = std::string(),
                            const int receiveHighWaterMark = Settings::RECEIVE_HIGH_WATER_MARK)
    {
        // libzmq gives the routing id, the joins carry the session id
        SocketOptions::SocketOptions socketOptions;
        socketOptions.receiveHighWaterMark = receiveHighWaterMark;
        if (!serverKey.empty()) {
            CurveKeyPair::CurveKeyPair curveKeyPair;
            if (CurveKeys::generate(curveKeyPair) != CurveKeys::KeyStatusType::VALID) {
                return false;
            }
            socketOptions.mechanismType = Definitions::MechanismType::CURVE;
            socketOptions.curvePublicKey = curveKeyPair.publicKey;
            socketOptions.curveSecretKey = curveKeyPair.secretKey;
            socketOptions.curveServerKey = serverKey;
        }

        // expose whether the player connected
        return this->socket.open(socketOptions) == Definitions::SocketStatusType::OPENED
               && this->socket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED;
    }

    /*
     * Send an envelope of a message type with the next request id and get the request id.
     */
    uint64_t send(const uint16_t messageType, const std::vector<uint8_t> &body)
    {
        // build the envelope
        const uint64_t requestId = this->nextRequestId;
        ++this->nextRequestId;
        const Envelope::Envelope envelope(messageType, requestId, this->sentWallTime, body);
        REQUIRE(envelope.getValid());
        this->sendBytes(envelope.getBytes());
        return requestId;
    }

    /*
     * Send bytes as the one frame of a message.
     */
    void sendBytes(const std::vector<uint8_t> &bytes)
    {
        // send without blocking
        std::vector<zmq::message_t> frames;
        frames.emplace_back(bytes.data(), bytes.size());
        REQUIRE(this->socket.send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Send a join request and get its request id.
     */
    uint64_t sendJoin(const uint8_t version,
                      const uint32_t roomId,
                      const std::string &name,
                      const std::vector<uint8_t> &ticket = std::vector<uint8_t>())
    {
        // the body is the join request with the session id
        const ArenaMessages::JoinRequest joinRequest(version, roomId, name, ticket, this->sessionId);
        REQUIRE(joinRequest.getValid());
        return this->send(ArenaDefinitions::fromArenaMessageType(
                              ArenaDefinitions::ArenaMessageType::JOIN_REQUEST),
                          joinRequest.getBytes());
    }

    /*
     * Send a join request on a connection whose handshake fails.
     * A DEALER drops its pipe when the handshake fails, so a request after that finds no pipe and would block.
     */
    void sendRefusedJoin(const std::string &name)
    {
        // the envelope of the join request
        const ArenaMessages::JoinRequest joinRequest(ArenaDefinitions::ARENA_PROTOCOL_VERSION,
                                                     0,
                                                     name,
                                                     std::vector<uint8_t>(),
                                                     this->sessionId);
        REQUIRE(joinRequest.getValid());
        const Envelope::Envelope envelope(ArenaDefinitions::fromArenaMessageType(
                                              ArenaDefinitions::ArenaMessageType::JOIN_REQUEST),
                                          this->nextRequestId,
                                          this->sentWallTime,
                                          joinRequest.getBytes());
        ++this->nextRequestId;
        REQUIRE(envelope.getValid());

        // send without blocking, the request waits for the handshake or finds the pipe gone
        std::vector<zmq::message_t> frames;
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        const Definitions::SocketStatusType socketStatus = this->socket.send(frames, true);
        REQUIRE((socketStatus == Definitions::SocketStatusType::SENT
                 || socketStatus == Definitions::SocketStatusType::WOULD_BLOCK));
    }

    /*
     * Send an input and get its request id.
     */
    uint64_t sendInput(const uint64_t sequence, const uint64_t tick, const uint8_t inputFlags)
    {
        // the body is the input
        const ArenaMessages::InputMessage inputMessage(sequence, tick, inputFlags);
        return this->send(ArenaDefinitions::fromArenaMessageType(
                              ArenaDefinitions::ArenaMessageType::INPUT),
                          inputMessage.getBytes());
    }

    /*
     * Send a NACK of a channel.
     */
    void sendNack(const ArenaDefinitions::ChannelType channelType, const uint64_t lastTick)
    {
        // the body is the NACK
        const ArenaMessages::NackMessage nackMessage(channelType, lastTick);
        [[maybe_unused]] const uint64_t requestId
            = this->send(ArenaDefinitions::fromArenaMessageType(
                             ArenaDefinitions::ArenaMessageType::NACK),
                         nackMessage.getBytes());
    }

    /*
     * Send a leave.
     */
    void sendLeave()
    {
        // the body is the empty array
        const ArenaMessages::LeaveMessage leaveMessage;
        [[maybe_unused]] const uint64_t requestId
            = this->send(ArenaDefinitions::fromArenaMessageType(
                             ArenaDefinitions::ArenaMessageType::LEAVE),
                         leaveMessage.getBytes());
    }

    /*
     * Send an application heartbeat.
     */
    void sendHeartbeat()
    {
        // the body is the heartbeat message
        const ControlMessages::HeartbeatMessage heartbeatMessage("mock", 1);
        [[maybe_unused]] const uint64_t requestId
            = this->send(Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                         heartbeatMessage.getBytes());
    }

    /*
     * Receive every waiting message and keep track of the envelopes and the snapshots.
     */
    void receiveAll()
    {
        // receive without blocking
        std::vector<zmq::message_t> frames;
        while (this->socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            if (frames.size() != 1) {
                continue;
            }
            Envelope::Envelope envelope;
            if (Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(0).data()),
                                       frames.at(0).size(),
                                       envelope)
                != Definitions::MessageStatusType::DECODED) {
                continue;
            }
            this->received.push_back(envelope);
            this->keepSnapshot(envelope);
        }
    }

    /*
     * Take the first envelope of a message type out of the received ones, get false when there is none.
     */
    [[nodiscard]] bool take(const ArenaDefinitions::ArenaMessageType arenaMessageType,
                            Envelope::Envelope &envelope)
    {
        // look for the type after the waiting messages
        this->receiveAll();
        for (std::deque<Envelope::Envelope>::iterator iterator = this->received.begin();
             iterator != this->received.end();
             ++iterator) {
            if (iterator->getMessageType()
                == ArenaDefinitions::fromArenaMessageType(arenaMessageType)) {
                envelope = *iterator;
                this->received.erase(iterator);
                return true;
            }
        }
        return false;
    }

    /*
     * Take the first error response out of the received envelopes, get false when there is none.
     */
    [[nodiscard]] bool takeError(Envelope::Envelope &envelope)
    {
        // look for the generic error type after the waiting messages
        this->receiveAll();
        for (std::deque<Envelope::Envelope>::iterator iterator = this->received.begin();
             iterator != this->received.end();
             ++iterator) {
            if (iterator->getMessageType()
                == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE)) {
                envelope = *iterator;
                this->received.erase(iterator);
                return true;
            }
        }
        return false;
    }

    /*
     * Wait for the answer to a join and get its result.
     */
    [[nodiscard]] ArenaMessages::JoinResult getJoinResult(uint64_t &requestId)
    {
        // wait for the join response
        Envelope::Envelope envelope;
        const bool answered = TestSupport::waitFor([this, &envelope]() {
            return this->take(ArenaDefinitions::ArenaMessageType::JOIN_RESPONSE, envelope);
        });
        REQUIRE(answered);
        const ArenaMessages::JoinResponse joinResponse(envelope.getBody().data(),
                                                       envelope.getBody().size());
        REQUIRE(joinResponse.getValid());
        requestId = envelope.getRequestId();
        return joinResponse.getJoinResult();
    }

    /*
     * Get the number of received envelopes of a message type that are still waiting.
     */
    [[nodiscard]] size_t getReceivedCount(const ArenaDefinitions::ArenaMessageType arenaMessageType)
    {
        // count the type after the waiting messages
        this->receiveAll();
        const uint16_t messageType = ArenaDefinitions::fromArenaMessageType(arenaMessageType);
        return static_cast<size_t>(std::count_if(this->received.cbegin(),
                                                 this->received.cend(),
                                                 [messageType](const Envelope::Envelope &envelope) {
                                                     // envelope must be of the type
                                                     return envelope.getMessageType()
                                                            == messageType;
                                                 }));
    }

    /*
     * Close the socket.
     */
    void close()
    {
        // close in the thread of the test
        this->socket.close();
    }

public:
    /*
     * Get the tick of the latest snapshot of the player view.
     */
    [[nodiscard]] uint64_t getSnapshotTick() const
    {
        // expose the tick
        return this->snapshotTick;
    }

    /*
     * Get the latest input sequence that a snapshot acknowledged.
     */
    [[nodiscard]] uint64_t getAcknowledgedSequence() const
    {
        // expose the sequence
        return this->acknowledgedSequence;
    }

    /*
     * Get the number of keyframes of the player view that arrived.
     */
    [[nodiscard]] uint64_t getKeyframeCount() const
    {
        // expose the count
        return this->keyframeCount;
    }

    /*
     * Get the number of deltas of the player view that arrived.
     */
    [[nodiscard]] uint64_t getDeltaCount() const
    {
        // expose the count
        return this->deltaCount;
    }

    /*
     * Get the entity states of the latest keyframe of the player view.
     */
    [[nodiscard]] const std::vector<ArenaMessages::EntityState> &getKeyframeStates() const
    {
        // expose the states
        return this->keyframeStates;
    }

private:
    /*
     * Keep track of a snapshot of the player view.
     */
    void keepSnapshot(const Envelope::Envelope &envelope)
    {
        // a keyframe replaces the states
        if (envelope.getMessageType()
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME)) {
            const ArenaMessages::KeyframeMessage keyframeMessage(envelope.getBody().data(),
                                                                 envelope.getBody().size());
            REQUIRE(keyframeMessage.getValid());
            this->snapshotTick = keyframeMessage.getTick();
            this->acknowledgedSequence = keyframeMessage.getAcknowledgedSequence();
            this->keyframeStates = keyframeMessage.getEntityStates();
            ++this->keyframeCount;
            return;
        }

        // a delta moves the tick and the acknowledgement
        if (envelope.getMessageType()
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::PLAYER_DELTA)) {
            const ArenaMessages::DeltaMessage deltaMessage(envelope.getBody().data(),
                                                           envelope.getBody().size());
            REQUIRE(deltaMessage.getValid());
            this->snapshotTick = deltaMessage.getTick();
            this->acknowledgedSequence = deltaMessage.getAcknowledgedSequence();
            ++this->deltaCount;
        }
    }

private:
    const std::vector<uint8_t> sessionId;         // session id that every join carries
    const std::chrono::milliseconds sentWallTime; // wall time of every envelope that the player sends
    Socket::Socket socket;                        // DEALER of the player
    std::deque<Envelope::Envelope> received;      // envelopes that nobody took yet
    uint64_t nextRequestId;                       // request id of the next message
    uint64_t snapshotTick;                        // tick of the latest snapshot
    uint64_t acknowledgedSequence;                // latest acknowledged input sequence
    uint64_t keyframeCount;                       // keyframes of the player view
    uint64_t deltaCount;                          // deltas of the player view
    std::vector<ArenaMessages::EntityState> keyframeStates; // states of the latest keyframe
};

} // namespace netcom::MockPlayer

#endif // NETCOM_MOCK_PLAYER_H
