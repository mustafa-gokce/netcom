#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

#include <msgpack.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/MessageInspector.h"
#include "../message/include/MessageReader.h"

/*
 * Fuzz entry point of the message reader.
 */
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // decode the bytes
    MessageReader::MessageReader messageReader;
    const Definitions::MessageStatusType messageStatusType = messageReader.open(data, size);

    // the inspector must give the same answer
    MessageInspector::MessageInspector messageInspector;
    if (messageInspector.inspect(data, size) != messageStatusType) {
        std::abort();
    }

    // a refused message leaves the reader closed
    if (messageStatusType != Definitions::MessageStatusType::DECODED) {
        if (messageReader.getOpened() || !messageReader.getObject().is_nil()) {
            std::abort();
        }
        return 0;
    }

    // a decoded message is not empty and within the size limit
    if (!messageReader.getOpened() || size == 0 || size > Settings::MaximumMessageSize) {
        std::abort();
    }

    // object packed again must not be longer than the received bytes
    msgpack::sbuffer firstBuffer;
    msgpack::pack(firstBuffer, messageReader.getObject());
    if (firstBuffer.size() > size) {
        std::abort();
    }

    // packed bytes must decode and pack to the same bytes again
    MessageReader::MessageReader secondReader;
    if (secondReader.open(reinterpret_cast<const uint8_t *>(firstBuffer.data()), firstBuffer.size())
        != Definitions::MessageStatusType::DECODED) {
        std::abort();
    }
    msgpack::sbuffer secondBuffer;
    msgpack::pack(secondBuffer, secondReader.getObject());
    if (secondBuffer.size() != firstBuffer.size()
        || std::string(secondBuffer.data(), secondBuffer.size())
               != std::string(firstBuffer.data(), firstBuffer.size())) {
        std::abort();
    }

    // closing the reader forgets the object
    messageReader.close();
    if (messageReader.getOpened() || !messageReader.getObject().is_nil()) {
        std::abort();
    }

    // input processed successfully
    return 0;
}
