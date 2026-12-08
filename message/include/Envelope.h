#ifndef NETCOM_ENVELOPE_H
#define NETCOM_ENVELOPE_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "../../core/include/Definitions.h"

namespace netcom::Envelope {

class Envelope final
{
public:
    /*
     * Frame of every netcom message: an array of version, message type, request id, sent time and body.
     * The body holds the MessagePack bytes of the message itself, so a broker forwards it without decoding it.
     * An envelope keeps the bytes that it was built from or encoded to, a forwarded envelope stays byte for byte equal.
     * A newer version may append fields, the reader of version 1 ignores them and keeps them in the bytes.
     */
    Envelope();
    explicit Envelope(uint16_t messageType,
                      uint64_t requestId,
                      std::chrono::milliseconds sentTime,
                      const std::vector<uint8_t> &body);
    explicit Envelope(const uint8_t *data, size_t size);
    ~Envelope() = default;

    // default copy constructor and copy assignment operator
    Envelope(const Envelope &) = default;
    Envelope &operator=(const Envelope &) = default;

    // default move constructor and move assignment operator
    Envelope(Envelope &&) = default;
    Envelope &operator=(Envelope &&) = default;

public:
    /*
     * Get the protocol version of the envelope.
     */
    [[nodiscard]] uint8_t getVersion() const;

    /*
     * Get the message type of the body.
     */
    [[nodiscard]] uint16_t getMessageType() const;

    /*
     * Get the request id that pairs a response with its request, zero for a message without one.
     */
    [[nodiscard]] uint64_t getRequestId() const;

    /*
     * Get the wall time at which the sender built the envelope.
     */
    [[nodiscard]] std::chrono::milliseconds getSentTime() const;

    /*
     * Get the MessagePack bytes of the body.
     */
    [[nodiscard]] const std::vector<uint8_t> &getBody() const;

    /*
     * Get the bytes of the whole envelope, empty for one that is not valid.
     */
    [[nodiscard]] const std::vector<uint8_t> &getBytes() const;

    /*
     * Get the result of building or decoding the envelope.
     */
    [[nodiscard]] Definitions::MessageStatusType getMessageStatusType() const;

    /*
     * Get whether the envelope was built or decoded without a problem.
     */
    [[nodiscard]] bool getValid() const;

private:
    uint8_t version;                                  // protocol version
    uint16_t messageType;                             // message type of the body
    uint64_t requestId;                               // request id, zero for none
    std::chrono::milliseconds sentTime;               // wall time of the sender
    std::vector<uint8_t> body;                        // MessagePack bytes of the message
    std::vector<uint8_t> bytes;                       // bytes of the whole envelope
    Definitions::MessageStatusType messageStatusType; // result of building or decoding
};

/*
 * Decode an envelope from bytes and get DECODED or the reason of the refusal.
 */
[[nodiscard]] Definitions::MessageStatusType readEnvelope(const uint8_t *data,
                                                          size_t size,
                                                          Envelope &envelope);

} // namespace netcom::Envelope

#endif // NETCOM_ENVELOPE_H
