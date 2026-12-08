#include "../include/ControlMessages.h"

#include <algorithm>

#include "../../core/include/Settings.h"
#include "../include/MessageReader.h"
#include "../include/MessageWriter.h"

namespace netcom::ControlMessages {

namespace {

/*
 * Get the result of writing the fields of a message and keep the written bytes when it succeeded.
 */
Definitions::MessageStatusType getBuiltMessageStatusType(
    const MessageWriter::MessageWriter &messageWriter, std::vector<uint8_t> &bytes)
{
    // fields must be within the limits
    if (!messageWriter.getValid()) {
        bytes.clear();
        return Definitions::MessageStatusType::LIMIT_EXCEEDED;
    }

    // keep the bytes
    bytes = messageWriter.getBytes();

    // message built successfully
    return Definitions::MessageStatusType::DECODED;
}

/*
 * Get the result of decoding the bytes of a message as an array of at least the field count.
 */
Definitions::MessageStatusType getOpenedMessageStatusType(const uint8_t *data,
                                                          const size_t size,
                                                          const size_t fieldCount,
                                                          std::vector<msgpack::object> &elements,
                                                          MessageReader::MessageReader &messageReader)
{
    // bytes must be a message
    const Definitions::MessageStatusType openedMessageStatusType = messageReader.open(data, size);
    if (openedMessageStatusType != Definitions::MessageStatusType::DECODED) {
        return openedMessageStatusType;
    }

    // message must be an array that holds the fields
    if (!MessageReader::readArray(messageReader.getObject(), fieldCount, elements)) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // message opened successfully
    return Definitions::MessageStatusType::DECODED;
}

} // namespace

uint8_t fromControlCommandType(const ControlCommandType controlCommandType)
{
    return static_cast<uint8_t>(controlCommandType);
}

ControlCommandType toControlCommandType(const uint8_t controlCommandType)
{
    switch (static_cast<ControlCommandType>(controlCommandType)) {
    case ControlCommandType::STATUS: {
        return ControlCommandType::STATUS;
    }
    case ControlCommandType::STATISTICS: {
        return ControlCommandType::STATISTICS;
    }
    case ControlCommandType::STOP: {
        return ControlCommandType::STOP;
    }
    case ControlCommandType::UNKNOWN:
    default: {
        return ControlCommandType::UNKNOWN;
    }
    }
}

std::string_view getControlCommandTypeText(const ControlCommandType controlCommandType)
{
    switch (controlCommandType) {
    case ControlCommandType::STATUS: {
        return {"STATUS"};
    }
    case ControlCommandType::STATISTICS: {
        return {"STATISTICS"};
    }
    case ControlCommandType::STOP: {
        return {"STOP"};
    }
    case ControlCommandType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

GenericMessage::GenericMessage()
    : bytes()
    , messageStatusType(Definitions::MessageStatusType::UNKNOWN)
{}

const std::vector<uint8_t> &GenericMessage::getBytes() const
{
    // expose the bytes
    return this->bytes;
}

Definitions::MessageStatusType GenericMessage::getMessageStatusType() const
{
    // expose the message status type
    return this->messageStatusType;
}

bool GenericMessage::getValid() const
{
    // expose whether the message is built or decoded
    return this->messageStatusType == Definitions::MessageStatusType::DECODED;
}

HeartbeatMessage::HeartbeatMessage(const std::string_view name, const uint64_t heartbeatCounter)
    : GenericMessage()
    , name(name)
    , heartbeatCounter(heartbeatCounter)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(Definitions::HEARTBEAT_FIELD_COUNT));
    messageWriter.writeString(this->name);
    messageWriter.writeUint(this->heartbeatCounter);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->name.clear();
        this->heartbeatCounter = 0;
    }
}

HeartbeatMessage::HeartbeatMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , name()
    , heartbeatCounter(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         Definitions::HEARTBEAT_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::string readName;
    uint64_t readHeartbeatCounter = 0;
    if (!MessageReader::readString(elements[0], Settings::MaximumStringSize, readName)
        || !MessageReader::readUint64(elements[1], readHeartbeatCounter)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->name = readName;
    this->heartbeatCounter = readHeartbeatCounter;
    this->bytes.assign(data, data + size);
}

std::string HeartbeatMessage::getName() const
{
    // expose the name
    return this->name;
}

uint64_t HeartbeatMessage::getHeartbeatCounter() const
{
    // expose the heartbeat counter
    return this->heartbeatCounter;
}

ErrorResponse::ErrorResponse(const Definitions::MessageStatusType refusedMessageStatusType,
                             const uint64_t requestId)
    : GenericMessage()
    , refusedMessageStatusType(refusedMessageStatusType)
    , requestId(requestId)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(Definitions::ERROR_RESPONSE_FIELD_COUNT));
    messageWriter.writeUint(Definitions::fromMessageStatusType(this->refusedMessageStatusType));
    messageWriter.writeUint(this->requestId);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->refusedMessageStatusType = Definitions::MessageStatusType::UNKNOWN;
        this->requestId = 0;
    }
}

ErrorResponse::ErrorResponse(const uint8_t *data, const size_t size)
    : GenericMessage()
    , refusedMessageStatusType(Definitions::MessageStatusType::UNKNOWN)
    , requestId(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         Definitions::ERROR_RESPONSE_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint8_t messageStatusTypeAsInteger = 0;
    uint64_t readRequestId = 0;
    if (!MessageReader::readUint8(elements[0], messageStatusTypeAsInteger)
        || !MessageReader::readUint64(elements[1], readRequestId)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // status must be one of the protocol
    const Definitions::MessageStatusType readRefusedMessageStatusType
        = Definitions::toMessageStatusType(messageStatusTypeAsInteger);
    if (Definitions::fromMessageStatusType(readRefusedMessageStatusType)
        != messageStatusTypeAsInteger) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->refusedMessageStatusType = readRefusedMessageStatusType;
    this->requestId = readRequestId;
    this->bytes.assign(data, data + size);
}

Definitions::MessageStatusType ErrorResponse::getRefusedMessageStatusType() const
{
    // expose the refused message status type
    return this->refusedMessageStatusType;
}

uint64_t ErrorResponse::getRequestId() const
{
    // expose the request id
    return this->requestId;
}

ControlRequest::ControlRequest(const ControlCommandType controlCommandType)
    : GenericMessage()
    , controlCommandType(controlCommandType)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(Definitions::CONTROL_REQUEST_FIELD_COUNT));
    messageWriter.writeUint(fromControlCommandType(this->controlCommandType));

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->controlCommandType = ControlCommandType::UNKNOWN;
    }
}

ControlRequest::ControlRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , controlCommandType(ControlCommandType::UNKNOWN)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         Definitions::CONTROL_REQUEST_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the field
    uint8_t controlCommandTypeAsInteger = 0;
    if (!MessageReader::readUint8(elements[0], controlCommandTypeAsInteger)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // command must be one of the protocol
    const ControlCommandType readControlCommandType = toControlCommandType(
        controlCommandTypeAsInteger);
    if (fromControlCommandType(readControlCommandType) != controlCommandTypeAsInteger) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the field and the bytes that it came from
    this->controlCommandType = readControlCommandType;
    this->bytes.assign(data, data + size);
}

ControlCommandType ControlRequest::getControlCommandType() const
{
    // expose the control command type
    return this->controlCommandType;
}

ControlResponse::ControlResponse()
    : GenericMessage()
    , controlCommandType(ControlCommandType::UNKNOWN)
    , statusText()
    , controlStatistics()
{}

ControlResponse::ControlResponse(const ControlCommandType controlCommandType,
                                 const std::string_view statusText,
                                 const std::vector<ControlStatistic> &controlStatistics)
    : GenericMessage()
    , controlCommandType(controlCommandType)
    , statusText(statusText)
    , controlStatistics(controlStatistics)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(Definitions::CONTROL_RESPONSE_FIELD_COUNT));
    messageWriter.writeUint(fromControlCommandType(this->controlCommandType));
    messageWriter.writeString(this->statusText);
    messageWriter.writeArray(static_cast<uint32_t>(this->controlStatistics.size()));
    std::for_each(this->controlStatistics.cbegin(),
                  this->controlStatistics.cend(),
                  [&messageWriter](const ControlStatistic &controlStatistic) {
                      // write one counter
                      messageWriter.writeArray(
                          static_cast<uint32_t>(Definitions::CONTROL_STATISTIC_FIELD_COUNT));
                      messageWriter.writeString(controlStatistic.name);
                      messageWriter.writeUint(controlStatistic.value);
                  });

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->controlCommandType = ControlCommandType::UNKNOWN;
        this->statusText.clear();
        this->controlStatistics.clear();
    }
}

ControlResponse::ControlResponse(const uint8_t *data, const size_t size)
    : ControlResponse()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         Definitions::CONTROL_RESPONSE_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint8_t controlCommandTypeAsInteger = 0;
    std::string readStatusText;
    std::vector<msgpack::object> statisticObjects;
    if (!MessageReader::readUint8(elements[0], controlCommandTypeAsInteger)
        || !MessageReader::readString(elements[1], Settings::MaximumStringSize, readStatusText)
        || !MessageReader::readArray(elements[2], 0, statisticObjects)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // command must be one of the protocol
    const ControlCommandType readControlCommandType = toControlCommandType(
        controlCommandTypeAsInteger);
    if (fromControlCommandType(readControlCommandType) != controlCommandTypeAsInteger) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // read every counter as an array of its name and its value
    std::vector<ControlStatistic> readControlStatistics;
    const bool statisticsRead
        = std::all_of(statisticObjects.cbegin(),
                      statisticObjects.cend(),
                      [&readControlStatistics](const msgpack::object &statisticObject) {
                          // read the fields of one counter
                          std::vector<msgpack::object> statisticElements;
                          ControlStatistic controlStatistic;
                          if (!MessageReader::readArray(statisticObject,
                                                        Definitions::CONTROL_STATISTIC_FIELD_COUNT,
                                                        statisticElements)
                              || !MessageReader::readString(statisticElements[0],
                                                            Settings::MaximumStringSize,
                                                            controlStatistic.name)
                              || !MessageReader::readUint64(statisticElements[1],
                                                            controlStatistic.value)) {
                              return false;
                          }

                          // keep the counter
                          readControlStatistics.push_back(controlStatistic);
                          return true;
                      });
    if (!statisticsRead) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->controlCommandType = readControlCommandType;
    this->statusText = readStatusText;
    this->controlStatistics = readControlStatistics;
    this->bytes.assign(data, data + size);
}

ControlCommandType ControlResponse::getControlCommandType() const
{
    // expose the control command type
    return this->controlCommandType;
}

std::string ControlResponse::getStatusText() const
{
    // expose the status text
    return this->statusText;
}

const std::vector<ControlStatistic> &ControlResponse::getControlStatistics() const
{
    // expose the control statistics
    return this->controlStatistics;
}

} // namespace netcom::ControlMessages
