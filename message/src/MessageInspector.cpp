#include "../include/MessageInspector.h"

#include <algorithm>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

#include "../../core/include/Utils.h"

namespace netcom::MessageInspector {

namespace {

/*
 * Get a number as text with every digit that the type needs to read it back.
 */
std::string getFloatText(const double value, const int digitCount)
{
    // write the number in the classic locale
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::setprecision(digitCount) << value;

    // expose the text
    return stream.str();
}

/*
 * Get the text of the bytes of a string with the unprintable bytes as hex escapes, cut after a few bytes.
 */
std::string getQuotedText(const char *value, const size_t size)
{
    // add every shown byte
    static constexpr size_t maximumShownSize = 64;
    static constexpr uint8_t firstPrintableByte = 0x20;
    static constexpr uint8_t lastPrintableByte = 0x7E;
    static constexpr size_t byteDigitCount = 2;
    std::string quotedText = "\"";
    const size_t shownSize = std::min(size, maximumShownSize);
    std::for_each(value, value + shownSize, [&quotedText](const char character) {
        // add a quote or a backslash after a backslash
        if (character == '"' || character == '\\') {
            quotedText.push_back('\\');
            quotedText.push_back(character);
            return;
        }

        // add a printable byte as it is
        const uint8_t byte = static_cast<uint8_t>(character);
        if (byte >= firstPrintableByte && byte <= lastPrintableByte) {
            quotedText.push_back(character);
            return;
        }

        // add any other byte as a hex escape
        quotedText += "\\x" + Utils::getHexText(byte, byteDigitCount);
    });

    // mark the bytes that are left out
    if (shownSize < size) {
        quotedText += "...";
    }

    // expose the text
    return quotedText + "\"";
}

/*
 * Get the hex text of the bytes of a binary or an extension, cut after a few bytes.
 */
std::string getBytesText(const char *value, const size_t size)
{
    // show the first bytes
    static constexpr size_t maximumShownSize = 16;
    const size_t shownSize = std::min(size, maximumShownSize);
    std::string bytesText = Utils::getHexText(reinterpret_cast<const uint8_t *>(value), shownSize);

    // mark the bytes that are left out
    if (shownSize < size) {
        bytesText += " ...";
    }

    // expose the text
    return bytesText;
}

} // namespace

bool peekType(const uint8_t *data, const size_t size, msgpack::type::object_type &objectType)
{
    // bytes must exist
    if (data == nullptr || size == 0) {
        return false;
    }

    // the first byte decides the format
    const uint8_t firstByte = data[0];
    if (firstByte <= 0x7F) {
        objectType = msgpack::type::object_type::POSITIVE_INTEGER;
    } else if (firstByte <= 0x8F) {
        objectType = msgpack::type::object_type::MAP;
    } else if (firstByte <= 0x9F) {
        objectType = msgpack::type::object_type::ARRAY;
    } else if (firstByte <= 0xBF) {
        objectType = msgpack::type::object_type::STR;
    } else if (firstByte >= 0xE0) {
        objectType = msgpack::type::object_type::NEGATIVE_INTEGER;
    } else {
        switch (firstByte) {
        case 0xC0: {
            objectType = msgpack::type::object_type::NIL;
            break;
        }
        case 0xC2:
        case 0xC3: {
            objectType = msgpack::type::object_type::BOOLEAN;
            break;
        }
        case 0xC4:
        case 0xC5:
        case 0xC6: {
            objectType = msgpack::type::object_type::BIN;
            break;
        }
        case 0xC7:
        case 0xC8:
        case 0xC9:
        case 0xD4:
        case 0xD5:
        case 0xD6:
        case 0xD7:
        case 0xD8: {
            objectType = msgpack::type::object_type::EXT;
            break;
        }
        case 0xCA: {
            objectType = msgpack::type::object_type::FLOAT32;
            break;
        }
        case 0xCB: {
            objectType = msgpack::type::object_type::FLOAT64;
            break;
        }
        case 0xCC:
        case 0xCD:
        case 0xCE:
        case 0xCF: {
            objectType = msgpack::type::object_type::POSITIVE_INTEGER;
            break;
        }
        case 0xD0:
        case 0xD1:
        case 0xD2:
        case 0xD3: {
            // value byte must be there to show the sign
            if (size < 2) {
                return false;
            }

            // sign of the value decides the type
            objectType = (data[1] & 0x80) != 0 ? msgpack::type::object_type::NEGATIVE_INTEGER
                                               : msgpack::type::object_type::POSITIVE_INTEGER;
            break;
        }
        case 0xD9:
        case 0xDA:
        case 0xDB: {
            objectType = msgpack::type::object_type::STR;
            break;
        }
        case 0xDC:
        case 0xDD: {
            objectType = msgpack::type::object_type::ARRAY;
            break;
        }
        case 0xDE:
        case 0xDF: {
            objectType = msgpack::type::object_type::MAP;
            break;
        }
        case 0xC1:
        default: {
            return false;
        }
        }
    }

    // type found successfully
    return true;
}

Definitions::MessageStatusType getMessageText(const uint8_t *data,
                                              const size_t size,
                                              std::string &text)
{
    // inspect the bytes with the text on
    text.clear();
    MessageInspector messageInspector;
    messageInspector.textWanted = true;
    const Definitions::MessageStatusType messageStatusType = messageInspector.inspect(data, size);

    // take the text of a decoded message only
    if (messageStatusType == Definitions::MessageStatusType::DECODED) {
        text.swap(messageInspector.text);
    }

    // expose the status
    return messageStatusType;
}

MessageInspector::MessageInspector()
    : MessageInspector(MessageLimits())
{}

MessageInspector::MessageInspector(const MessageLimits &messageLimits)
    : messageLimits(messageLimits)
    , messageStatusType(Definitions::MessageStatusType::UNKNOWN)
    , messageSize(0)
    , nodeCount(0)
    , depth(0)
    , nestingDepth(0)
    , parsedSize(0)
    , textWanted(false)
    , text()
{}

MessageInspector::~MessageInspector() {}

Definitions::MessageStatusType MessageInspector::inspect(const uint8_t *data, const size_t size)
{
    // forget the last inspection and count the root node
    this->messageStatusType = Definitions::MessageStatusType::UNKNOWN;
    this->messageSize = size;
    this->nodeCount = 1;
    this->depth = 0;
    this->nestingDepth = 0;
    this->parsedSize = 0;
    this->text.clear();

    // size must be within the maximum message size
    if (size > this->messageLimits.maximumMessageSize) {
        this->messageStatusType = Definitions::MessageStatusType::TOO_LARGE;
        return this->messageStatusType;
    }

    // bytes must exist
    if (size == 0) {
        this->messageStatusType = Definitions::MessageStatusType::TRUNCATED;
        return this->messageStatusType;
    }
    if (data == nullptr) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return this->messageStatusType;
    }

    // walk the first object
    size_t offset = 0;
    const bool parsed = msgpack::parse(reinterpret_cast<const char *>(data), size, offset, *this);
    this->parsedSize = offset;

    // a refused walk has its reason
    if (!parsed) {
        this->setStatus(Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        return this->messageStatusType;
    }

    // object must end with the message
    if (offset != size) {
        this->messageStatusType = Definitions::MessageStatusType::TRAILING_BYTES;
        return this->messageStatusType;
    }

    // message inspected successfully
    this->messageStatusType = Definitions::MessageStatusType::DECODED;
    return this->messageStatusType;
}

size_t MessageInspector::getNodeCount() const
{
    // expose the node count
    return this->nodeCount;
}

size_t MessageInspector::getNestingDepth() const
{
    // expose the nesting depth
    return this->nestingDepth;
}

size_t MessageInspector::getParsedSize() const
{
    // expose the parsed size
    return this->parsedSize;
}

bool MessageInspector::visit_nil()
{
    // add the node to the text
    if (this->textWanted) {
        this->addLine("nil");
    }
    return true;
}

bool MessageInspector::visit_boolean(const bool value)
{
    // add the node to the text
    if (this->textWanted) {
        this->addLine(value ? "bool true" : "bool false");
    }
    return true;
}

bool MessageInspector::visit_positive_integer(const uint64_t value)
{
    // add the node to the text
    if (this->textWanted) {
        this->addLine("uint " + std::to_string(value));
    }
    return true;
}

bool MessageInspector::visit_negative_integer(const int64_t value)
{
    // add the node to the text
    if (this->textWanted) {
        this->addLine("int " + std::to_string(value));
    }
    return true;
}

bool MessageInspector::visit_float32(const float value)
{
    // add the node to the text
    if (this->textWanted) {
        this->addLine(
            "float32 "
            + getFloatText(static_cast<double>(value), std::numeric_limits<float>::max_digits10));
    }
    return true;
}

bool MessageInspector::visit_float64(const double value)
{
    // add the node to the text
    if (this->textWanted) {
        this->addLine("float64 " + getFloatText(value, std::numeric_limits<double>::max_digits10));
    }
    return true;
}

bool MessageInspector::visit_str(const char *value, const uint32_t size)
{
    // string must be within the maximum string size
    if (size > this->messageLimits.maximumStringSize) {
        this->setStatus(Definitions::MessageStatusType::LIMIT_EXCEEDED);
        return false;
    }

    // add the node to the text
    if (this->textWanted) {
        this->addLine("str " + std::to_string(size) + " " + getQuotedText(value, size));
    }
    return true;
}

bool MessageInspector::visit_bin(const char *value, const uint32_t size)
{
    // binary must be within the maximum binary size
    if (size > this->messageLimits.maximumBinarySize) {
        this->setStatus(Definitions::MessageStatusType::LIMIT_EXCEEDED);
        return false;
    }

    // add the node to the text
    if (this->textWanted) {
        this->addLine("bin " + std::to_string(size) + " " + getBytesText(value, size));
    }
    return true;
}

bool MessageInspector::visit_ext(const char *value, const size_t size)
{
    // extension must hold its type byte
    if (size == 0) {
        this->setStatus(Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        return false;
    }

    // extension must be within the maximum extension size
    const size_t dataSize = size - 1;
    if (dataSize > this->messageLimits.maximumExtensionSize) {
        this->setStatus(Definitions::MessageStatusType::LIMIT_EXCEEDED);
        return false;
    }

    // add the node to the text
    if (this->textWanted) {
        this->addLine("ext " + std::to_string(static_cast<int>(static_cast<int8_t>(value[0]))) + " "
                      + std::to_string(dataSize) + " " + getBytesText(value + 1, dataSize));
    }
    return true;
}

bool MessageInspector::start_array(const uint32_t size)
{
    // element count must be within the maximum array size
    if (size > this->messageLimits.maximumArraySize) {
        this->setStatus(Definitions::MessageStatusType::LIMIT_EXCEEDED);
        return false;
    }

    // nesting must be within the maximum nesting depth
    if (this->depth + 1 > this->messageLimits.maximumNestingDepth) {
        this->setStatus(Definitions::MessageStatusType::LIMIT_EXCEEDED);
        return false;
    }

    // elements must fit into the message
    if (!this->addNodes(size)) {
        return false;
    }

    // add the node to the text and enter the array
    if (this->textWanted) {
        this->addLine("array " + std::to_string(size));
    }
    ++this->depth;
    this->nestingDepth = std::max(this->nestingDepth, this->depth);
    return true;
}

bool MessageInspector::end_array()
{
    // leave the array
    if (this->depth > 0) {
        --this->depth;
    }
    return true;
}

bool MessageInspector::start_map(const uint32_t size)
{
    // pair count must be within the maximum map size
    if (size > this->messageLimits.maximumMapSize) {
        this->setStatus(Definitions::MessageStatusType::LIMIT_EXCEEDED);
        return false;
    }

    // nesting must be within the maximum nesting depth
    if (this->depth + 1 > this->messageLimits.maximumNestingDepth) {
        this->setStatus(Definitions::MessageStatusType::LIMIT_EXCEEDED);
        return false;
    }

    // keys and values must fit into the message
    if (!this->addNodes(2 * static_cast<size_t>(size))) {
        return false;
    }

    // add the node to the text and enter the map
    if (this->textWanted) {
        this->addLine("map " + std::to_string(size));
    }
    ++this->depth;
    this->nestingDepth = std::max(this->nestingDepth, this->depth);
    return true;
}

bool MessageInspector::end_map()
{
    // leave the map
    if (this->depth > 0) {
        --this->depth;
    }
    return true;
}

void MessageInspector::parse_error([[maybe_unused]] const size_t parsedOffset,
                                   [[maybe_unused]] const size_t errorOffset)
{
    // refuse the byte
    this->setStatus(Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

void MessageInspector::insufficient_bytes([[maybe_unused]] const size_t parsedOffset,
                                          [[maybe_unused]] const size_t errorOffset)
{
    // refuse the end of the bytes
    this->setStatus(Definitions::MessageStatusType::TRUNCATED);
}

bool MessageInspector::addNodes(const size_t declaredNodeCount)
{
    // every node takes at least one byte of the message
    this->nodeCount += declaredNodeCount;
    if (this->nodeCount > this->messageSize) {
        this->setStatus(Definitions::MessageStatusType::TRUNCATED);
        return false;
    }

    // nodes added successfully
    return true;
}

void MessageInspector::setStatus(const Definitions::MessageStatusType refusedMessageStatusType)
{
    // keep the first reason
    if (this->messageStatusType == Definitions::MessageStatusType::UNKNOWN) {
        this->messageStatusType = refusedMessageStatusType;
    }
}

void MessageInspector::addLine(const std::string &line)
{
    // indent the line by its depth
    static constexpr size_t indentWidth = 2;
    this->text.append(this->depth * indentWidth, ' ');
    this->text += line;
    this->text.push_back('\n');
}

} // namespace netcom::MessageInspector
