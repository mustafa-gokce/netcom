#include "../include/Envelope.h"

#include "../../core/include/Settings.h"
#include "../include/MessageReader.h"
#include "../include/MessageWriter.h"

namespace netcom::Envelope {

Envelope::Envelope()
    : version(0)
    , messageType(0)
    , requestId(0)
    , sentTime(std::chrono::milliseconds::zero())
    , body()
    , bytes()
    , messageStatusType(Definitions::MessageStatusType::UNKNOWN)
{}

Envelope::Envelope(const uint16_t messageType,
                   const uint64_t requestId,
                   const std::chrono::milliseconds sentTime,
                   const std::vector<uint8_t> &body)
    : version(Definitions::PROTOCOL_VERSION)
    , messageType(messageType)
    , requestId(requestId)
    , sentTime(sentTime)
    , body(body)
    , bytes()
    , messageStatusType(Definitions::MessageStatusType::UNKNOWN)
{
    // body must be within the maximum binary size
    if (this->body.size() > Settings::MaximumBinarySize) {
        this->messageStatusType = Definitions::MessageStatusType::LIMIT_EXCEEDED;
        this->body.clear();
        return;
    }

    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(Definitions::ENVELOPE_FIELD_COUNT));
    messageWriter.writeUint(this->version);
    messageWriter.writeUint(this->messageType);
    messageWriter.writeUint(this->requestId);
    messageWriter.writeInt(this->sentTime.count());
    messageWriter.writeBinary(this->body.data(), this->body.size());

    // fields must fit into a message
    if (!messageWriter.getValid()) {
        this->messageStatusType = Definitions::MessageStatusType::TOO_LARGE;
        this->body.clear();
        return;
    }

    // keep the bytes
    this->bytes = messageWriter.getBytes();
    this->messageStatusType = Definitions::MessageStatusType::DECODED;
}

Envelope::Envelope(const uint8_t *data, const size_t size)
    : Envelope()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    const Definitions::MessageStatusType openedMessageStatusType = messageReader.open(data, size);
    if (openedMessageStatusType != Definitions::MessageStatusType::DECODED) {
        this->messageStatusType = openedMessageStatusType;
        return;
    }

    // version must come first in the layout of every version
    std::vector<msgpack::object> elements;
    if (!MessageReader::readArray(messageReader.getObject(), 1, elements)
        || !MessageReader::readUint8(elements.front(), this->version)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // version must be the protocol version
    if (this->version != Definitions::PROTOCOL_VERSION) {
        this->messageStatusType = Definitions::MessageStatusType::UNSUPPORTED_VERSION;
        return;
    }

    // array must hold every field of the version
    if (elements.size() < Definitions::ENVELOPE_FIELD_COUNT) {
        this->version = 0;
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // read the fields in wire order
    int64_t sentTimeCount = 0;
    if (!MessageReader::readUint16(elements[1], this->messageType)
        || !MessageReader::readUint64(elements[2], this->requestId)
        || !MessageReader::readInt64(elements[3], sentTimeCount)
        || !MessageReader::readBinary(elements[4], Settings::MaximumBinarySize, this->body)) {
        this->version = 0;
        this->messageType = 0;
        this->requestId = 0;
        this->body.clear();
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the sent time and the bytes that the fields came from
    this->sentTime = std::chrono::milliseconds(sentTimeCount);
    this->bytes.assign(data, data + size);
    this->messageStatusType = Definitions::MessageStatusType::DECODED;
}

uint8_t Envelope::getVersion() const
{
    // expose the version
    return this->version;
}

uint16_t Envelope::getMessageType() const
{
    // expose the message type
    return this->messageType;
}

uint64_t Envelope::getRequestId() const
{
    // expose the request id
    return this->requestId;
}

std::chrono::milliseconds Envelope::getSentTime() const
{
    // expose the sent time
    return this->sentTime;
}

const std::vector<uint8_t> &Envelope::getBody() const
{
    // expose the body
    return this->body;
}

const std::vector<uint8_t> &Envelope::getBytes() const
{
    // expose the bytes
    return this->bytes;
}

Definitions::MessageStatusType Envelope::getMessageStatusType() const
{
    // expose the message status type
    return this->messageStatusType;
}

bool Envelope::getValid() const
{
    // expose whether the envelope is decoded
    return this->messageStatusType == Definitions::MessageStatusType::DECODED;
}

Definitions::MessageStatusType readEnvelope(const uint8_t *data,
                                            const size_t size,
                                            Envelope &envelope)
{
    // replace the envelope by the decoded one
    envelope = Envelope(data, size);

    // expose the result
    return envelope.getMessageStatusType();
}

} // namespace netcom::Envelope
