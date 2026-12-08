#ifndef NETCOM_SUBSCRIBER_H
#define NETCOM_SUBSCRIBER_H

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../core/include/Definitions.h"
#include "../../transport/include/Context.h"
#include "../../transport/include/Socket.h"
#include "../../transport/include/SocketOptions.h"
#include "../include/SequenceTracker.h"
#include "../include/SubscriberHandler.h"

namespace netcom::Subscriber {

class Subscriber final
{
public:
    /*
     * SUB with prefix subscriptions and a sequence tracker per topic that reports gaps and drops duplicates.
     * The owner adds the socket to its reactor and hands its messages to the subscriber.
     * A conflated subscriber reads the single frame form, the owner sets the conflate option of its socket.
     * Every call belongs to the thread that opened the socket.
     */
    explicit Subscriber(Context::Context &context,
                        SubscriberHandler::SubscriberHandler &subscriberHandler,
                        std::string_view name,
                        bool conflated);
    ~Subscriber();

    // delete copy constructor and copy assignment operator
    Subscriber(const Subscriber &) = delete;
    Subscriber &operator=(const Subscriber &) = delete;

    // delete move constructor and move assignment operator
    Subscriber(Subscriber &&) = delete;
    Subscriber &operator=(Subscriber &&) = delete;

public:
    /*
     * Open the socket in the calling thread and connect it.
     */
    [[nodiscard]] Definitions::SocketStatusType open(
        const std::string &endpoint,
        const SocketOptions::SocketOptions &socketOptions = SocketOptions::SocketOptions());

    /*
     * Subscribe to the topics that start with the prefix, an empty prefix subscribes to every topic.
     */
    [[nodiscard]] Definitions::SocketStatusType subscribe(std::string_view prefix);

    /*
     * Unsubscribe from a prefix.
     */
    [[nodiscard]] Definitions::SocketStatusType unsubscribe(std::string_view prefix);

    /*
     * Decode a publication, track its sequence and notify the handler.
     * A gap is reported before the publication that revealed it, a duplicate is dropped.
     * Sequence 1 after sequence 2 or a later one is a restarted publisher and passes as a new epoch.
     */
    [[nodiscard]] Definitions::MessageStatusType onReceivedMessage(
        std::vector<zmq::message_t> &frames);

    /*
     * Close the socket and keep the sequence tracker, so a gap during the disconnection is found.
     */
    void close();

public:
    /*
     * Get the socket that the reactor of the owner watches.
     */
    [[nodiscard]] Socket::Socket &getSocket();

    /*
     * Get the number of publications handed to the handler.
     */
    [[nodiscard]] uint64_t getPublicationCount() const;

    /*
     * Get the sequence tracker of the topics.
     */
    [[nodiscard]] const SequenceTracker::SequenceTracker &getSequenceTracker() const;

private:
    SubscriberHandler::SubscriberHandler &subscriberHandler; // reference for subscriber handler
    const bool conflated;                                    // one frame per publication
    Socket::Socket socket;                                   // SUB socket
    SequenceTracker::SequenceTracker sequenceTracker;        // sequences of the topics
    uint64_t publicationCount;                               // publications handed to the handler
};

} // namespace netcom::Subscriber

#endif // NETCOM_SUBSCRIBER_H
