#ifndef NETCOM_SUBSCRIBER_HANDLER_H
#define NETCOM_SUBSCRIBER_HANDLER_H

#include <cstdint>
#include <string>

#include "../../message/include/Envelope.h"

namespace netcom::SubscriberHandler {

class SubscriberHandler
{
public:
    /*
     * Listener of a subscriber, called in the thread that owns the subscriber.
     */
    SubscriberHandler() = default;
    virtual ~SubscriberHandler();

    // delete copy constructor and copy assignment operator
    SubscriberHandler(const SubscriberHandler &) = delete;
    SubscriberHandler &operator=(const SubscriberHandler &) = delete;

    // delete move constructor and move assignment operator
    SubscriberHandler(SubscriberHandler &&) = delete;
    SubscriberHandler &operator=(SubscriberHandler &&) = delete;

public:
    /*
     * Listen for a publication of a topic, duplicates are dropped before.
     */
    virtual void onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope)
        = 0;

    /*
     * Listen for missing publications of a topic, both ends included.
     */
    virtual void onReceivedGap(const std::string &topic, uint64_t firstMissing, uint64_t lastMissing)
        = 0;
};

} // namespace netcom::SubscriberHandler

#endif // NETCOM_SUBSCRIBER_HANDLER_H
