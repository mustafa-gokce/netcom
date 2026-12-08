#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

#include <msgpack.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/MessageInspector.h"

/*
 * Fuzz entry point of the message inspector.
 */
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // inspect the bytes
    MessageInspector::MessageInspector messageInspector;
    const Definitions::MessageStatusType messageStatusType = messageInspector.inspect(data, size);

    // reason must be one that the inspector gives
    if (messageStatusType == Definitions::MessageStatusType::UNKNOWN
        || messageStatusType == Definitions::MessageStatusType::OUT_OF_MEMORY
        || messageStatusType == Definitions::MessageStatusType::UNSUPPORTED_VERSION
        || messageStatusType == Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE
        || messageStatusType == Definitions::MessageStatusType::BUSY) {
        std::abort();
    }

    // a message above the size limit is refused first
    if ((size > Settings::MaximumMessageSize)
        != (messageStatusType == Definitions::MessageStatusType::TOO_LARGE)) {
        std::abort();
    }

    // the parsed bytes never pass the input and the nesting never passes the limit
    if (messageInspector.getParsedSize() > size
        || messageInspector.getNestingDepth() > Settings::MaximumNestingDepth) {
        std::abort();
    }

    // the text dump gives the same answer as the inspector
    std::string text;
    if (MessageInspector::getMessageText(data, size, text) != messageStatusType) {
        std::abort();
    }

    // bytes after the object leave bytes unparsed
    if (messageStatusType == Definitions::MessageStatusType::TRAILING_BYTES
        && messageInspector.getParsedSize() >= size) {
        std::abort();
    }

    // a refused message has no text
    if (messageStatusType != Definitions::MessageStatusType::DECODED) {
        if (!text.empty()) {
            std::abort();
        }
        return 0;
    }

    // a decoded message is parsed to its last byte and its text has a line per node
    msgpack::type::object_type objectType = msgpack::type::object_type::NIL;
    if (messageInspector.getParsedSize() != size || messageInspector.getNodeCount() == 0
        || messageInspector.getNodeCount() > size
        || !MessageInspector::peekType(data, size, objectType)
        || std::count(text.cbegin(), text.cend(), '\n')
               != static_cast<std::ptrdiff_t>(messageInspector.getNodeCount())) {
        std::abort();
    }

    // every shorter prefix of a short message is truncated
    static constexpr size_t maximumPrefixCheckSize = 256;
    if (size > maximumPrefixCheckSize) {
        return 0;
    }
    for (size_t prefixSize = 0; prefixSize < size; ++prefixSize) {
        MessageInspector::MessageInspector prefixInspector;
        if (prefixInspector.inspect(data, prefixSize) != Definitions::MessageStatusType::TRUNCATED) {
            std::abort();
        }
    }

    // input processed successfully
    return 0;
}
