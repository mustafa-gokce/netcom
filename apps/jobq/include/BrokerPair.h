#ifndef NETCOM_BROKER_PAIR_H
#define NETCOM_BROKER_PAIR_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../message/include/Envelope.h"
#include "../../../patterns/include/Publisher.h"
#include "../../../patterns/include/Subscriber.h"
#include "../../../patterns/include/SubscriberHandler.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/JobqDefinitions.h"

namespace netcom::BrokerPair {

/*
 * Pair role type, the role that a broker starts with.
 */
enum class PairRoleType : uint8_t {
    UNKNOWN = 0, // unknown pair role
    SINGLE = 1,  // broker without a peer, always active
    PRIMARY = 2, // broker that is active when both start
    BACKUP = 3,  // broker that takes over when the primary is gone and a client asks
};

/*
 * Pair role type to string.
 */
std::string_view fromPairRoleType(PairRoleType pairRoleType);

/*
 * String to pair role type.
 */
PairRoleType toPairRoleType(std::string_view pairRoleType);

/*
 * Pair event type, the events of the Binary Star state machine.
 */
enum class PairEventType : uint8_t {
    UNKNOWN = 0,        // unknown pair event
    PEER_PRIMARY = 1,   // peer state PRIMARY arrived
    PEER_BACKUP = 2,    // peer state BACKUP arrived
    PEER_ACTIVE = 3,    // peer state ACTIVE arrived
    PEER_PASSIVE = 4,   // peer state PASSIVE arrived
    CLIENT_REQUEST = 5, // a client asked this broker
};

/*
 * Pair event type to string.
 */
std::string_view fromPairEventType(PairEventType pairEventType);

/*
 * String to pair event type.
 */
PairEventType toPairEventType(std::string_view pairEventType);

/*
 * Result of a pair event.
 */
enum class PairResultType : uint8_t {
    UNKNOWN = 0,  // unknown result
    ACCEPTED = 1, // event was taken, a client request may be served
    REFUSED = 2,  // client request must be dropped, this broker does not serve now
    FATAL = 3,    // both brokers are active, both passive or both have one role, the broker stops
};

/*
 * Pair result type to string.
 */
std::string_view fromPairResultType(PairResultType pairResultType);

/*
 * String to pair result type.
 */
PairResultType toPairResultType(std::string_view pairResultType);

class BrokerPair final : public SubscriberHandler::SubscriberHandler
{
public:
    /*
     * Binary Star pair of a broker: its state, a PUB of its own state and a SUB of the state of its peer.
     * The passive broker takes over only when its peer was silent for the peer silence timeout and a client asks.
     * No job state is replicated, a broker that takes over starts with an empty queue or its own journal.
     * A SINGLE broker has no sockets and is always active.
     */
    explicit BrokerPair(Context::Context &context,
                        const Clock::Clock &clock,
                        PairRoleType pairRoleType,
                        std::string_view brokerName);
    ~BrokerPair() final;

    // delete copy constructor and copy assignment operator
    BrokerPair(const BrokerPair &) = delete;
    BrokerPair &operator=(const BrokerPair &) = delete;

    // delete move constructor and move assignment operator
    BrokerPair(BrokerPair &&) = delete;
    BrokerPair &operator=(BrokerPair &&) = delete;

public:
    /*
     * Bind the state publisher, connect the subscriber to the peer and add the subscriber to the reactor.
     * A SINGLE broker opens nothing and gets true.
     */
    [[nodiscard]] bool open(Reactor::Reactor &reactor,
                            const std::string &stateEndpoint,
                            const std::string &peerEndpoint,
                            const SocketOptions::SocketOptions &publisherOptions,
                            const SocketOptions::SocketOptions &subscriberOptions);

    /*
     * Close the sockets.
     */
    void close();

    /*
     * Get whether a received message belongs to the subscriber of the pair.
     */
    [[nodiscard]] bool getOwnSocket(size_t socketIndex) const;

    /*
     * Decode a peer state of the subscriber and run its event.
     */
    void onReceivedMessage(std::vector<zmq::message_t> &frames);

    /*
     * Run the client request event before a client request is served.
     */
    [[nodiscard]] PairResultType onClientRequest(std::chrono::milliseconds currentTime);

    /*
     * Run an event of the state machine at the current time.
     */
    [[nodiscard]] PairResultType handleEvent(PairEventType pairEventType,
                                             std::chrono::milliseconds currentTime);

    /*
     * Publish the own state every peer state period.
     */
    void maintain(std::chrono::milliseconds currentTime);

    /*
     * Listen for a peer state publication.
     */
    void onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope) final;

    /*
     * Listen for a gap in the peer states, which is harmless because every state replaces the one before.
     */
    void onReceivedGap(const std::string &topic, uint64_t firstMissing, uint64_t lastMissing) final;

public:
    /*
     * Get the Binary Star state.
     */
    [[nodiscard]] JobqDefinitions::PairStateType getPairStateType() const;

    /*
     * Get the role that the broker started with.
     */
    [[nodiscard]] PairRoleType getPairRoleType() const;

    /*
     * Get whether the broker serves clients and workers.
     */
    [[nodiscard]] bool getActive() const;

    /*
     * Get whether the state machine met a fatal event.
     */
    [[nodiscard]] bool getFatal() const;

    /*
     * Get the steady time at which the peer was last heard, zero when it never was.
     */
    [[nodiscard]] std::chrono::milliseconds getPeerSeenTime() const;

    /*
     * Get the bound endpoint of the state publisher.
     */
    [[nodiscard]] std::string getStateEndpoint() const;

private:
    /*
     * Change the state and log the change as "<broker>: <state>".
     */
    void setPairStateType(JobqDefinitions::PairStateType pairStateType);

    /*
     * Get whether the peer was silent for the peer silence timeout.
     */
    [[nodiscard]] bool getPeerSilent(std::chrono::milliseconds currentTime) const;

private:
    const Clock::Clock &clock;                    // reference for clock
    const PairRoleType pairRoleType;              // role that the broker started with
    const std::string brokerName;                 // name of the broker in the peer state
    Publisher::Publisher publisher;               // PUB of the own state
    Subscriber::Subscriber subscriber;            // SUB of the state of the peer
    size_t subscriberIndex;                       // reactor index of the subscriber
    bool opened;                                  // sockets are open
    JobqDefinitions::PairStateType pairStateType; // state of the Binary Star pair
    bool fatal;                                   // a fatal event happened
    std::chrono::milliseconds peerSeenTime;       // steady time of the last peer state
    std::chrono::milliseconds lastPublishTime;    // steady time of the last own state
    std::chrono::milliseconds startTime;          // steady time at which the broker started
    bool peerHeard;                               // a peer state arrived
    bool published;                               // the current state was published
};

} // namespace netcom::BrokerPair

#endif // NETCOM_BROKER_PAIR_H
