#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/Envelope.h"

/*
 * Fuzz entry point of the envelope.
 */
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // decode the bytes
    const Envelope::Envelope envelope(data, size);

    // the result tells whether the envelope is valid
    const bool decoded = envelope.getMessageStatusType() == Definitions::MessageStatusType::DECODED;
    if (envelope.getValid() != decoded
        || envelope.getMessageStatusType() == Definitions::MessageStatusType::UNKNOWN) {
        std::abort();
    }

    // the read function gives the same result
    Envelope::Envelope readEnvelope;
    if (Envelope::readEnvelope(data, size, readEnvelope) != envelope.getMessageStatusType()
        || readEnvelope.getBytes() != envelope.getBytes()) {
        std::abort();
    }

    // an envelope that is not valid holds nothing
    if (!decoded) {
        if (!envelope.getBytes().empty() || !envelope.getBody().empty()) {
            std::abort();
        }
        return 0;
    }

    // a valid envelope keeps the received bytes and a body within the limit
    if (envelope.getVersion() != Definitions::PROTOCOL_VERSION
        || envelope.getBytes() != std::vector<uint8_t>(data, data + size)
        || envelope.getBody().size() > Settings::MaximumBinarySize) {
        std::abort();
    }

    // rebuilt envelope must be valid and not longer than the received bytes
    const Envelope::Envelope rebuilt(envelope.getMessageType(),
                                     envelope.getRequestId(),
                                     envelope.getSentTime(),
                                     envelope.getBody());
    if (!rebuilt.getValid() || rebuilt.getBytes().size() > Settings::MaximumMessageSize
        || rebuilt.getBytes().size() > size) {
        std::abort();
    }

    // bytes of the rebuilt envelope must give back every field
    const Envelope::Envelope second(rebuilt.getBytes().data(), rebuilt.getBytes().size());
    if (!second.getValid() || second.getMessageType() != envelope.getMessageType()
        || second.getRequestId() != envelope.getRequestId()
        || second.getSentTime() != envelope.getSentTime() || second.getBody() != envelope.getBody()
        || second.getBytes() != rebuilt.getBytes()) {
        std::abort();
    }

    // input processed successfully
    return 0;
}
