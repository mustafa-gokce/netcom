#include "../include/RpcMessage.h"

#include <algorithm>

#include <msgpack.hpp>

#include "../../core/include/Settings.h"
#include "../include/MessageReader.h"
#include "../include/MessageWriter.h"

namespace netcom::RpcMessage {

namespace {

/*
 * Get the field count of a msgpack-rpc message type, zero for an unknown one.
 */
[[nodiscard]] size_t getFieldCount(const RpcMessageType rpcMessageType)
{
    switch (rpcMessageType) {
    case RpcMessageType::REQUEST: {
        return Definitions::RPC_REQUEST_FIELD_COUNT;
    }
    case RpcMessageType::RESPONSE: {
        return Definitions::RPC_RESPONSE_FIELD_COUNT;
    }
    case RpcMessageType::NOTIFICATION: {
        return Definitions::RPC_NOTIFICATION_FIELD_COUNT;
    }
    case RpcMessageType::UNKNOWN:
    default: {
        return 0;
    }
    }
}

/*
 * Get the result of writing the fields of a message and keep the written bytes when it succeeded.
 * The fields are written when the bytes of every embedded object are one object of the form that it needs.
 */
[[nodiscard]] Definitions::MessageStatusType getBuiltMessageStatusType(
    const MessageWriter::MessageWriter &messageWriter,
    const bool fieldsWritten,
    std::vector<uint8_t> &bytes)
{
    // fields must be within the limits
    if (!messageWriter.getValid()) {
        bytes.clear();
        return Definitions::MessageStatusType::LIMIT_EXCEEDED;
    }

    // embedded objects must be whole
    if (!fieldsWritten) {
        bytes.clear();
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // keep the bytes when a receiver with the same limits reads them, the message nests its objects one level deeper
    bytes = messageWriter.getBytes();
    MessageInspector::MessageInspector messageInspector;
    const Definitions::MessageStatusType inspectedMessageStatusType
        = messageInspector.inspect(bytes.data(), bytes.size());
    if (inspectedMessageStatusType != Definitions::MessageStatusType::DECODED) {
        bytes.clear();
    }

    // expose the result
    return inspectedMessageStatusType;
}

/*
 * Get the result of decoding the bytes of a message as the array of a msgpack-rpc message type.
 * The array must hold exactly the fields of the type, msgpack-rpc has no optional fields.
 */
[[nodiscard]] Definitions::MessageStatusType getOpenedMessageStatusType(
    const uint8_t *data,
    const size_t size,
    const RpcMessageType rpcMessageType,
    std::vector<msgpack::object> &elements,
    MessageReader::MessageReader &messageReader)
{
    // bytes must be a message
    const Definitions::MessageStatusType openedMessageStatusType = messageReader.open(data, size);
    if (openedMessageStatusType != Definitions::MessageStatusType::DECODED) {
        return openedMessageStatusType;
    }

    // message must be an array of the fields of its type
    const size_t fieldCount = getFieldCount(rpcMessageType);
    if (!MessageReader::readArray(messageReader.getObject(), fieldCount, elements)
        || elements.size() != fieldCount) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // first field must name the type
    uint8_t rpcMessageTypeAsInteger = 0;
    if (!MessageReader::readUint8(elements[0], rpcMessageTypeAsInteger)
        || toRpcMessageType(rpcMessageTypeAsInteger) != rpcMessageType) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // message opened successfully
    return Definitions::MessageStatusType::DECODED;
}

/*
 * Get the MessagePack bytes of a decoded object, written again within the limits.
 */
[[nodiscard]] bool readObjectBytes(const msgpack::object &object,
                                   const MessageInspector::MessageLimits &messageLimits,
                                   std::vector<uint8_t> &objectBytes)
{
    // write the object alone
    MessageWriter::MessageWriter messageWriter(messageLimits);
    messageWriter.writeObject(object);
    if (!messageWriter.getValid()) {
        return false;
    }

    // keep its bytes
    objectBytes = messageWriter.getBytes();
    return true;
}

/*
 * Write the MessagePack bytes of one object, which must be an array when an array is required.
 * Get false for bytes that are not one such object.
 */
[[nodiscard]] bool writeEncoded(const std::vector<uint8_t> &objectBytes,
                                const bool arrayRequired,
                                MessageWriter::MessageWriter &messageWriter)
{
    // bytes must decode to one object
    MessageReader::MessageReader messageReader;
    if (messageReader.open(objectBytes.data(), objectBytes.size())
        != Definitions::MessageStatusType::DECODED) {
        return false;
    }

    // params must be an array
    if (arrayRequired && messageReader.getObject().type != msgpack::type::object_type::ARRAY) {
        return false;
    }

    // write the decoded object
    messageWriter.writeObject(messageReader.getObject());
    return true;
}

/*
 * Read the code and the text of an error of the form [code, text].
 */
[[nodiscard]] bool readError(const std::vector<uint8_t> &error,
                             uint64_t &errorCode,
                             std::string &errorText)
{
    // error must be an array of a code and a text
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    if (messageReader.open(error.data(), error.size()) != Definitions::MessageStatusType::DECODED
        || !MessageReader::readArray(messageReader.getObject(),
                                     Definitions::RPC_ERROR_FIELD_COUNT,
                                     elements)) {
        return false;
    }

    // read the code and the text
    return MessageReader::readUint64(elements[0], errorCode)
           && MessageReader::readString(elements[1], Settings::MaximumStringSize, errorText);
}

} // namespace

uint8_t fromRpcMessageType(const RpcMessageType rpcMessageType)
{
    return static_cast<uint8_t>(rpcMessageType);
}

RpcMessageType toRpcMessageType(const uint8_t rpcMessageType)
{
    switch (static_cast<RpcMessageType>(rpcMessageType)) {
    case RpcMessageType::REQUEST: {
        return RpcMessageType::REQUEST;
    }
    case RpcMessageType::RESPONSE: {
        return RpcMessageType::RESPONSE;
    }
    case RpcMessageType::NOTIFICATION: {
        return RpcMessageType::NOTIFICATION;
    }
    case RpcMessageType::UNKNOWN:
    default: {
        return RpcMessageType::UNKNOWN;
    }
    }
}

RpcMessageType getRpcMessageType(const uint8_t *data, const size_t size)
{
    // markers of the array formats and of the unsigned integer of 8 bits
    static constexpr uint8_t fixArrayMarker = 0x90;
    static constexpr uint8_t fixArrayCountMask = 0x0F;
    static constexpr uint8_t array16Marker = 0xDC;
    static constexpr uint8_t array32Marker = 0xDD;
    static constexpr uint8_t positiveFixIntMaximum = 0x7F;
    static constexpr uint8_t uint8Marker = 0xCC;
    static constexpr size_t bitsPerByte = 8;
    if (data == nullptr || size == 0) {
        return RpcMessageType::UNKNOWN;
    }

    // array header gives the element count and its own size
    size_t headerSize = 1;
    if ((data[0] & static_cast<uint8_t>(~fixArrayCountMask)) != fixArrayMarker) {
        if (data[0] == array16Marker) {
            headerSize = 3;
        } else if (data[0] == array32Marker) {
            headerSize = 5;
        } else {
            return RpcMessageType::UNKNOWN;
        }
    }
    if (size <= headerSize) {
        return RpcMessageType::UNKNOWN;
    }
    size_t elementCount = data[0] & fixArrayCountMask;
    if (headerSize > 1) {
        elementCount = 0;
        for (size_t index = 1; index < headerSize; ++index) {
            elementCount = (elementCount << bitsPerByte) | data[index];
        }
    }

    // first element is the type as a positive fixint or an unsigned integer of 8 bits
    uint8_t rpcMessageTypeAsInteger = data[headerSize];
    if (rpcMessageTypeAsInteger > positiveFixIntMaximum) {
        if (rpcMessageTypeAsInteger != uint8Marker || size <= headerSize + 1) {
            return RpcMessageType::UNKNOWN;
        }
        rpcMessageTypeAsInteger = data[headerSize + 1];
    }

    // element count must be the field count of the type
    const RpcMessageType rpcMessageType = toRpcMessageType(rpcMessageTypeAsInteger);
    if (rpcMessageType == RpcMessageType::UNKNOWN || elementCount != getFieldCount(rpcMessageType)) {
        return RpcMessageType::UNKNOWN;
    }

    // expose the type
    return rpcMessageType;
}

std::vector<uint8_t> getNilBytes()
{
    // nil is one byte
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeNil();
    return messageWriter.getBytes();
}

std::vector<uint8_t> getErrorBytes(const Definitions::MessageStatusType messageStatusType)
{
    // the status as integer and its text
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(Definitions::RPC_ERROR_FIELD_COUNT));
    messageWriter.writeUint(Definitions::fromMessageStatusType(messageStatusType));
    messageWriter.writeString(Definitions::getMessageStatusTypeText(messageStatusType));
    return messageWriter.getBytes();
}

RpcRequest::RpcRequest(const uint32_t messageId,
                       const std::string_view method,
                       const std::vector<uint8_t> &params)
    : GenericMessage()
    , messageId(messageId)
    , method(method)
    , params(params)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(Definitions::RPC_REQUEST_FIELD_COUNT));
    messageWriter.writeUint(fromRpcMessageType(RpcMessageType::REQUEST));
    messageWriter.writeUint(this->messageId);
    messageWriter.writeString(this->method);
    const bool paramsWritten = writeEncoded(this->params, true, messageWriter);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, paramsWritten, this->bytes);
    if (!this->getValid()) {
        this->messageId = 0;
        this->method.clear();
        this->params.clear();
    }
}

RpcRequest::RpcRequest(const uint8_t *data,
                       const size_t size,
                       const MessageInspector::MessageLimits &messageLimits)
    : GenericMessage()
    , messageId(0)
    , method()
    , params()
{
    // decode the bytes
    MessageReader::MessageReader messageReader(messageLimits);
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         RpcMessageType::REQUEST,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order, the params must be an array
    uint32_t readMessageId = 0;
    std::string readMethod;
    std::vector<uint8_t> readParams;
    if (!MessageReader::readUint32(elements[1], readMessageId)
        || !MessageReader::readString(elements[2], messageLimits.maximumStringSize, readMethod)
        || elements[3].type != msgpack::type::object_type::ARRAY
        || !readObjectBytes(elements[3], messageLimits, readParams)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->messageId = readMessageId;
    this->method = readMethod;
    this->params = readParams;
    this->bytes.assign(data, data + size);
}

uint32_t RpcRequest::getMessageId() const
{
    // expose the message id
    return this->messageId;
}

std::string RpcRequest::getMethod() const
{
    // expose the method
    return this->method;
}

const std::vector<uint8_t> &RpcRequest::getParams() const
{
    // expose the params
    return this->params;
}

RpcResponse::RpcResponse(const uint32_t messageId,
                         const std::vector<uint8_t> &error,
                         const std::vector<uint8_t> &result)
    : GenericMessage()
    , messageId(messageId)
    , error(error)
    , result(result)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(Definitions::RPC_RESPONSE_FIELD_COUNT));
    messageWriter.writeUint(fromRpcMessageType(RpcMessageType::RESPONSE));
    messageWriter.writeUint(this->messageId);
    const bool errorWritten = writeEncoded(this->error, false, messageWriter);
    const bool resultWritten = writeEncoded(this->result, false, messageWriter);

    // a call succeeds or fails, so one of the two is nil
    const bool nilWritten = this->error == getNilBytes() || this->result == getNilBytes();

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter,
                                                        errorWritten && resultWritten && nilWritten,
                                                        this->bytes);
    if (!this->getValid()) {
        this->messageId = 0;
        this->error.clear();
        this->result.clear();
    }
}

RpcResponse::RpcResponse(const uint32_t messageId,
                         const Definitions::MessageStatusType errorMessageStatusType)
    : RpcResponse(messageId, getErrorBytes(errorMessageStatusType), getNilBytes())
{}

RpcResponse::RpcResponse(const uint8_t *data,
                         const size_t size,
                         const MessageInspector::MessageLimits &messageLimits)
    : GenericMessage()
    , messageId(0)
    , error()
    , result()
{
    // decode the bytes
    MessageReader::MessageReader messageReader(messageLimits);
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         RpcMessageType::RESPONSE,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order, error and result are written again as bytes of their own
    uint32_t readMessageId = 0;
    std::vector<uint8_t> readError;
    std::vector<uint8_t> readResult;
    if (!MessageReader::readUint32(elements[1], readMessageId)
        || !readObjectBytes(elements[2], messageLimits, readError)
        || !readObjectBytes(elements[3], messageLimits, readResult)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->messageId = readMessageId;
    this->error = readError;
    this->result = readResult;
    this->bytes.assign(data, data + size);
}

uint32_t RpcResponse::getMessageId() const
{
    // expose the message id
    return this->messageId;
}

const std::vector<uint8_t> &RpcResponse::getError() const
{
    // expose the error
    return this->error;
}

const std::vector<uint8_t> &RpcResponse::getResult() const
{
    // expose the result
    return this->result;
}

bool RpcResponse::getFailed() const
{
    // a response that is not valid has no error to tell
    return this->getValid() && this->error != getNilBytes();
}

uint64_t RpcResponse::getErrorCode() const
{
    // an error of another form has no code
    uint64_t errorCode = 0;
    std::string errorText;
    if (!readError(this->error, errorCode, errorText)) {
        return 0;
    }

    // expose the code
    return errorCode;
}

std::string RpcResponse::getErrorText() const
{
    // an error of another form has no text
    uint64_t errorCode = 0;
    std::string errorText;
    if (!readError(this->error, errorCode, errorText)) {
        return {};
    }

    // expose the text
    return errorText;
}

RpcNotification::RpcNotification(const std::string_view method, const std::vector<uint8_t> &params)
    : GenericMessage()
    , method(method)
    , params(params)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(Definitions::RPC_NOTIFICATION_FIELD_COUNT));
    messageWriter.writeUint(fromRpcMessageType(RpcMessageType::NOTIFICATION));
    messageWriter.writeString(this->method);
    const bool paramsWritten = writeEncoded(this->params, true, messageWriter);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, paramsWritten, this->bytes);
    if (!this->getValid()) {
        this->method.clear();
        this->params.clear();
    }
}

RpcNotification::RpcNotification(const uint8_t *data,
                                 const size_t size,
                                 const MessageInspector::MessageLimits &messageLimits)
    : GenericMessage()
    , method()
    , params()
{
    // decode the bytes
    MessageReader::MessageReader messageReader(messageLimits);
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         RpcMessageType::NOTIFICATION,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order, the params must be an array
    std::string readMethod;
    std::vector<uint8_t> readParams;
    if (!MessageReader::readString(elements[1], messageLimits.maximumStringSize, readMethod)
        || elements[2].type != msgpack::type::object_type::ARRAY
        || !readObjectBytes(elements[2], messageLimits, readParams)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->method = readMethod;
    this->params = readParams;
    this->bytes.assign(data, data + size);
}

std::string RpcNotification::getMethod() const
{
    // expose the method
    return this->method;
}

const std::vector<uint8_t> &RpcNotification::getParams() const
{
    // expose the params
    return this->params;
}

RpcStreamReader::RpcStreamReader()
    : RpcStreamReader(MessageInspector::MessageLimits())
{}

RpcStreamReader::RpcStreamReader(const MessageInspector::MessageLimits &messageLimits)
    : messageLimits(messageLimits)
    , messageInspector(messageLimits)
    , buffer()
    , bufferStart(0)
    , refusedMessageStatusType(Definitions::MessageStatusType::UNKNOWN)
{}

RpcStreamReader::~RpcStreamReader() {}

void RpcStreamReader::feed(const uint8_t *data, const size_t size)
{
    // a chunk without bytes changes nothing, a refused stream takes no more bytes
    if (data == nullptr || size == 0
        || this->refusedMessageStatusType != Definitions::MessageStatusType::UNKNOWN) {
        return;
    }

    // forget the bytes that are read already
    if (this->bufferStart > 0) {
        this->buffer.erase(this->buffer.begin(),
                           this->buffer.begin() + static_cast<std::ptrdiff_t>(this->bufferStart));
        this->bufferStart = 0;
    }

    // keep the chunk behind the buffered bytes
    this->buffer.insert(this->buffer.end(), data, data + size);
}

Definitions::MessageStatusType RpcStreamReader::next(std::vector<uint8_t> &messageBytes)
{
    // a refused stream stays refused
    if (this->refusedMessageStatusType != Definitions::MessageStatusType::UNKNOWN) {
        return this->refusedMessageStatusType;
    }

    // inspect the first message, which never spans more than the maximum message size
    const size_t bufferedSize = this->buffer.size() - this->bufferStart;
    if (bufferedSize == 0) {
        return Definitions::MessageStatusType::TRUNCATED;
    }
    const uint8_t *data = this->buffer.data() + this->bufferStart;
    const size_t inspectedSize = std::min(bufferedSize, this->messageLimits.maximumMessageSize);
    const Definitions::MessageStatusType inspectedMessageStatusType
        = this->messageInspector.inspect(data, inspectedSize);

    // a message that is not complete waits for more bytes, unless it fills the maximum message size already
    if (inspectedMessageStatusType == Definitions::MessageStatusType::TRUNCATED
        && inspectedSize < this->messageLimits.maximumMessageSize) {
        return Definitions::MessageStatusType::TRUNCATED;
    }
    if (inspectedMessageStatusType == Definitions::MessageStatusType::TRUNCATED) {
        return this->refuse(Definitions::MessageStatusType::TOO_LARGE);
    }

    // bytes that are no MessagePack object within the limits end the stream
    if (inspectedMessageStatusType != Definitions::MessageStatusType::DECODED
        && inspectedMessageStatusType != Definitions::MessageStatusType::TRAILING_BYTES) {
        return this->refuse(inspectedMessageStatusType);
    }

    // object must be a msgpack-rpc message
    const size_t messageSize = this->messageInspector.getParsedSize();
    if (getRpcMessageType(data, messageSize) == RpcMessageType::UNKNOWN) {
        return this->refuse(Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
    }

    // hand out the bytes of the message
    messageBytes.assign(data, data + messageSize);
    this->bufferStart += messageSize;
    return Definitions::MessageStatusType::DECODED;
}

void RpcStreamReader::clear()
{
    // forget the bytes and the refusal
    this->buffer.clear();
    this->bufferStart = 0;
    this->refusedMessageStatusType = Definitions::MessageStatusType::UNKNOWN;
}

Definitions::MessageStatusType RpcStreamReader::refuse(
    const Definitions::MessageStatusType messageStatusType)
{
    // the bytes of a refused stream are of no use any more
    this->clear();
    this->refusedMessageStatusType = messageStatusType;
    return this->refusedMessageStatusType;
}

size_t RpcStreamReader::getBufferedSize() const
{
    // expose the bytes that are not read yet
    return this->buffer.size() - this->bufferStart;
}

} // namespace netcom::RpcMessage
