#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include <msgpack.hpp>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/CRC32.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

/*
 * Counters of one transfer, by name: sent, blocked, received, referenced, peak, credit, corrupt, slots, sentChecksum and receivedChecksum.
 */
using Report = std::map<std::string, uint64_t>;

/*
 * Buffers of the sender, the bytes of every chunk body; a deque never moves a buffer that a message points at.
 */
using Buffers = std::deque<std::vector<uint8_t>>;

/*
 * Flags of the buffers of the sender: whether a message still points at the buffer of the same index.
 */
using Flags = std::deque<std::atomic<bool>>;

/*
 * Free function of a message: the buffer may be used again.
 */
void releaseSlot(void *data, void *hint);

/*
 * Reference function of msgpack::unpack: strings and binaries stay in the frame, no copy.
 */
[[nodiscard]] bool referenceInFrame(msgpack::type::object_type type,
                                    std::size_t size,
                                    void *userData);

/*
 * Get the index of a free buffer of the sender, a new one when every buffer is still lent out.
 */
[[nodiscard]] size_t getFreeSlot(Buffers &buffers, Flags &flags, size_t chunkSize);

/*
 * Send the chunk with its header frame and its body frame, both taken from one vrefbuffer.
 * The vrefbuffer copies the header and only references the body, so the body frame is the buffer itself.
 * Get the status of the send.
 */
[[nodiscard]] netcom::Definitions::SocketStatusType sendChunk(netcom::Socket::Socket &sender,
                                                              Buffers &buffers,
                                                              Flags &flags,
                                                              uint64_t index,
                                                              uint64_t chunkCount,
                                                              size_t chunkSize,
                                                              Report &report);

/*
 * Receive one chunk, decode its header by reference and check its body.
 * Get false when the message is not a chunk.
 */
[[nodiscard]] bool receiveChunk(netcom::Socket::Socket &receiver, Report &report);

/*
 * Send a credit message to the sender.
 */
[[nodiscard]] bool sendCredit(netcom::Socket::Socket &receiver, uint64_t credit);

/*
 * Receive a credit message and get its credit, zero when it is not one.
 */
[[nodiscard]] uint64_t receiveCredit(netcom::Socket::Socket &sender);

/*
 * Run the whole transfer in this thread.
 * The sender stops at its credit, or with hwmOnly only at the default high-water marks.
 * Then the receiver consumes what is queued.
 */
[[nodiscard]] bool runTransfer(netcom::Context::Context &context,
                               uint64_t chunkCount,
                               size_t chunkSize,
                               uint64_t credit,
                               bool hwmOnly,
                               Report &report);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t defaultChunkCount = 16;
    static constexpr uint64_t maximumChunkCount = 100000;
    static constexpr uint64_t preferredChunkSize = 4096;
    static constexpr uint64_t defaultChunkSize = std::min<uint64_t>(preferredChunkSize,
                                                                    Settings::MaximumMessageSize);
    static constexpr uint64_t defaultCredit = 8;
    static constexpr uint64_t maximumCredit = 1024;
    CommandLine::CommandLine commandLine("netcom_example_41_zero_copy_decode", "");
    commandLine.addNumberOption("--chunks",
                                "N",
                                "chunks of the large result",
                                defaultChunkCount,
                                1,
                                maximumChunkCount);
    commandLine.addNumberOption("--chunk-size",
                                "BYTES",
                                "bytes of one chunk, at most the maximum message size",
                                defaultChunkSize,
                                1,
                                Settings::MaximumMessageSize);
    commandLine.addNumberOption("--credit",
                                "N",
                                "chunks that the receiver grants at first",
                                defaultCredit,
                                1,
                                maximumCredit);
    commandLine.addFlag("--hwm-only",
                        "send without credit, only the default high-water marks stop the sender");
    commandLine.addNote(
        "It decodes every chunk by reference from its message and checks the CRC32.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // settings of the example
    const uint64_t chunkCount = commandLine.getNumber("--chunks");
    const size_t chunkSize = static_cast<size_t>(commandLine.getNumber("--chunk-size"));
    const uint64_t credit = commandLine.getNumber("--credit");
    const bool hwmOnly = commandLine.getFlag("--hwm-only");
    Utils::printLine(
        "chunks " + std::to_string(chunkCount) + " of " + std::to_string(chunkSize) + " bytes, "
        + (hwmOnly ? "no credit, high-water mark only" : "credit window " + std::to_string(credit)));

    // run the transfer
    Context::Context context;
    Report report;
    if (!runTransfer(context, chunkCount, chunkSize, credit, hwmOnly, report)) {
        Utils::logWarning("The transfer failed");
        return 1;
    }

    // report what happened
    Utils::printLine("sent " + std::to_string(report["sent"]) + ", received "
                     + std::to_string(report["received"]) + ", sends refused "
                     + std::to_string(report["blocked"]));
    Utils::printLine("most chunks outstanding " + std::to_string(report["peak"])
                     + ", buffers allocated " + std::to_string(report["slots"])
                     + ", credit messages " + std::to_string(report["credit"]));
    Utils::printLine("headers decoded by reference " + std::to_string(report["referenced"])
                     + ", chunks with a wrong CRC32 " + std::to_string(report["corrupt"]));

    // the result must be whole; the credit window must have held, without it only a full queue stops the sender
    const bool wholeResult = report["received"] == chunkCount && report["corrupt"] == 0
                             && report["referenced"] == chunkCount
                             && report["sentChecksum"] == report["receivedChecksum"];
    const bool flowHeld = hwmOnly ? report["blocked"] > 0 || report["peak"] == chunkCount
                                  : report["blocked"] == 0 && report["peak"] <= credit;
    if (!wholeResult || !flowHeld) {
        Utils::logWarning("The transfer did not behave as expected");
        return 1;
    }
    if (!hwmOnly) {
        Utils::printLine("all chunks arrived, never more than the credit in flight");
    } else if (report["blocked"] > 0) {
        Utils::printLine("all chunks arrived, only the full queue stopped the sender");
    } else {
        Utils::printLine("all chunks arrived, the whole result waited in the queue at once");
    }

    // example finished successfully
    return 0;
}

void releaseSlot([[maybe_unused]] void *data, void *hint)
{
    // the bytes are free again, libzmq no longer reads them
    std::atomic<bool> *busy = static_cast<std::atomic<bool> *>(hint);
    busy->store(false);
}

bool referenceInFrame([[maybe_unused]] const msgpack::type::object_type type,
                      [[maybe_unused]] const std::size_t size,
                      [[maybe_unused]] void *userData)
{
    // every string and binary of the header stays in the frame
    return true;
}

size_t getFreeSlot(Buffers &buffers, Flags &flags, const size_t chunkSize)
{
    // reuse a buffer that libzmq freed
    const Flags::const_iterator freeFlag = std::find_if(flags.cbegin(),
                                                        flags.cend(),
                                                        [](const std::atomic<bool> &busy) {
                                                            return !busy.load();
                                                        });
    if (freeFlag != flags.cend()) {
        return static_cast<size_t>(std::distance(flags.cbegin(), freeFlag));
    }

    // all of them are lent out, so one more is needed
    buffers.emplace_back(chunkSize);
    flags.emplace_back();
    flags.back().store(false);
    return flags.size() - 1;
}

netcom::Definitions::SocketStatusType sendChunk(netcom::Socket::Socket &sender,
                                                Buffers &buffers,
                                                Flags &flags,
                                                const uint64_t index,
                                                const uint64_t chunkCount,
                                                const size_t chunkSize,
                                                Report &report)
{
    using namespace netcom;

    // the bytes of the chunk derive from its index, so the receiver can check the whole result
    static constexpr uint64_t indexFactor = 31;
    static constexpr uint64_t positionFactor = 7;
    static constexpr uint64_t byteMask = 0xFF;
    const size_t slotIndex = getFreeSlot(buffers, flags, chunkSize);
    std::vector<uint8_t> &bytes = buffers.at(slotIndex);
    report["slots"] = buffers.size();
    for (size_t position = 0; position < chunkSize; ++position) {
        bytes.at(position) = static_cast<uint8_t>((index * indexFactor + position * positionFactor)
                                                  & byteMask);
    }
    const uint32_t chunkChecksum = CRC32::getCRC32(bytes.data(), chunkSize);

    // the header is a small msgpack array: index, count, size, CRC32 and a label, its small writes are copied
    static constexpr uint32_t headerFieldCount = 5;
    msgpack::vrefbuffer chunkBuffer;
    msgpack::packer<msgpack::vrefbuffer> packer(chunkBuffer);
    packer.pack_array(headerFieldCount);
    packer.pack(index);
    packer.pack(chunkCount);
    packer.pack(static_cast<uint64_t>(chunkSize));
    packer.pack(chunkChecksum);
    packer.pack(std::string("chunk"));

    // the body is appended as a reference, so the vrefbuffer holds two pieces: the header and the body in place
    chunkBuffer.append_ref(reinterpret_cast<const char *>(bytes.data()), chunkSize);
    static constexpr size_t pieceCount = 2;
    if (chunkBuffer.vector_size() != pieceCount) {
        Utils::logWarning("The vrefbuffer of a chunk has "
                          + std::to_string(chunkBuffer.vector_size())
                          + " pieces instead of a header and a body");
        return Definitions::SocketStatusType::SEND_FAILED;
    }
    const msgpack::iovec *pieces = chunkBuffer.vector();

    // every piece is a frame: the small header is copied, the body frame points at the buffer and libzmq calls the free function when the message is gone
    flags.at(slotIndex).store(true);
    std::vector<zmq::message_t> frames;
    frames.emplace_back(pieces[0].iov_base, pieces[0].iov_len);
    frames.emplace_back(pieces[1].iov_base, pieces[1].iov_len, releaseSlot, &flags.at(slotIndex));
    const Definitions::SocketStatusType sendStatusType = sender.send(frames, true);

    // a chunk that was taken is part of the whole, one that was refused is built again later
    if (sendStatusType == Definitions::SocketStatusType::SENT) {
        report["sentChecksum"] = CRC32::getCRC32(static_cast<uint32_t>(report["sentChecksum"]),
                                                 bytes.data(),
                                                 chunkSize);
        ++report["sent"];
    }

    // a refused body frame calls the free function here, so its buffer is free again
    frames.clear();

    // expose the status of the send
    return sendStatusType;
}

bool receiveChunk(netcom::Socket::Socket &receiver, Report &report)
{
    using namespace netcom;

    // a chunk is a header frame and a body frame
    static constexpr size_t chunkFrameCount = 2;
    std::vector<zmq::message_t> frames;
    if (receiver.receive(frames, false) != Definitions::SocketStatusType::RECEIVED
        || frames.size() != chunkFrameCount) {
        return false;
    }

    // decode the header by reference: the string of the label points into the frame, nothing is copied
    static constexpr uint32_t headerFieldCount = 5;
    const zmq::message_t &headerFrame = frames.at(0);
    const msgpack::object_handle handle = msgpack::unpack(static_cast<const char *>(
                                                              headerFrame.data()),
                                                          headerFrame.size(),
                                                          referenceInFrame,
                                                          nullptr);
    const msgpack::object &header = handle.get();
    if (header.type != msgpack::type::object_type::ARRAY
        || header.via.array.size != headerFieldCount) {
        return false;
    }

    // every field must have its type before its value is read: four numbers, then the label
    const msgpack::object *fields = header.via.array.ptr;
    const msgpack::object &label = fields[headerFieldCount - 1];
    const bool numbersValid
        = std::all_of(fields, fields + headerFieldCount - 1, [](const msgpack::object &field) {
              return field.type == msgpack::type::object_type::POSITIVE_INTEGER;
          });
    if (!numbersValid || label.type != msgpack::type::object_type::STR) {
        return false;
    }
    const uint64_t index = fields[0].via.u64;
    const uint64_t bodySize = fields[2].via.u64;
    const uint32_t headerChecksum = static_cast<uint32_t>(fields[3].via.u64);
    const char *labelBegin = label.via.str.ptr;
    const char *frameBegin = static_cast<const char *>(headerFrame.data());
    if (labelBegin >= frameBegin && labelBegin < frameBegin + headerFrame.size()) {
        ++report["referenced"];
    }

    // the chunks arrive in order, every frame fits a message and the body checks against its header
    const zmq::message_t &bodyFrame = frames.at(1);
    const uint8_t *bodyBytes = static_cast<const uint8_t *>(bodyFrame.data());
    if (index != report["received"] || bodyFrame.size() != bodySize
        || bodyFrame.size() > Settings::MaximumMessageSize
        || CRC32::getCRC32(bodyBytes, bodyFrame.size()) != headerChecksum) {
        ++report["corrupt"];
    }
    report["receivedChecksum"] = CRC32::getCRC32(static_cast<uint32_t>(report["receivedChecksum"]),
                                                 bodyBytes,
                                                 bodyFrame.size());
    ++report["received"];

    // chunk received successfully
    return true;
}

bool sendCredit(netcom::Socket::Socket &receiver, const uint64_t credit)
{
    using namespace netcom;

    // the credit is a msgpack array of one number
    msgpack::sbuffer creditBuffer;
    msgpack::packer<msgpack::sbuffer> packer(creditBuffer);
    packer.pack_array(1);
    packer.pack(credit);
    std::vector<zmq::message_t> frames;
    frames.emplace_back(creditBuffer.data(), creditBuffer.size());
    return receiver.send(frames, true) == Definitions::SocketStatusType::SENT;
}

uint64_t receiveCredit(netcom::Socket::Socket &sender)
{
    using namespace netcom;

    // one frame with an array of one number
    std::vector<zmq::message_t> frames;
    if (sender.receive(frames, false) != Definitions::SocketStatusType::RECEIVED
        || frames.size() != 1) {
        return 0;
    }
    const msgpack::object_handle handle = msgpack::unpack(static_cast<const char *>(
                                                              frames.at(0).data()),
                                                          frames.at(0).size());
    const msgpack::object &credit = handle.get();
    if (credit.type != msgpack::type::object_type::ARRAY || credit.via.array.size != 1
        || credit.via.array.ptr[0].type != msgpack::type::object_type::POSITIVE_INTEGER) {
        return 0;
    }

    // expose the credit
    return credit.via.array.ptr[0].via.u64;
}

bool runTransfer(netcom::Context::Context &context,
                 const uint64_t chunkCount,
                 const size_t chunkSize,
                 const uint64_t credit,
                 const bool hwmOnly,
                 Report &report)
{
    using namespace netcom;

    // two DEALERs over inproc, chunks go one way and credit goes back; without credit the default queues hold
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
    if (!hwmOnly) {
        // with credit the queues have no limit and only the credit stops the sender, a small queue could refuse a send because libzmq tells the writer about the reads only in batches
        static constexpr int unlimitedHighWaterMark = 0;
        socketOptions.sendHighWaterMark = unlimitedHighWaterMark;
        socketOptions.receiveHighWaterMark = unlimitedHighWaterMark;
    }
    const std::string endpoint = Endpoint::getInprocEndpoint("zero_copy_decode");
    Socket::Socket sender(context, Definitions::SocketType::DEALER, "sender");
    Socket::Socket receiver(context, Definitions::SocketType::DEALER, "receiver");
    if (sender.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || sender.bind(endpoint) != Definitions::SocketStatusType::BOUND
        || receiver.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || receiver.connect(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        Utils::logWarning("Can not open the sockets of the transfer");
        return false;
    }

    // the receiver gives back half of the window after every half window of chunks
    const uint64_t creditStep = std::max<uint64_t>(1, credit / 2);
    Buffers buffers;
    Flags flags;
    uint64_t allowedCount = credit;
    uint64_t nextIndex = 0;
    uint64_t grantedMessageCount = 0;
    uint64_t receivedMessageCount = 0;
    uint64_t stalledRounds = 0;
    bool waitingForQueue = false;
    while (report["received"] < chunkCount) {
        // the sender sends while the credit lasts, or in the high-water mark mode until a send blocks
        bool blocked = false;
        while (nextIndex < chunkCount && !blocked && (hwmOnly || report["sent"] < allowedCount)) {
            const Definitions::SocketStatusType sendStatusType
                = sendChunk(sender, buffers, flags, nextIndex, chunkCount, chunkSize, report);
            if (sendStatusType == Definitions::SocketStatusType::SENT) {
                waitingForQueue = false;
                ++nextIndex;
            } else if (sendStatusType == Definitions::SocketStatusType::WOULD_BLOCK) {
                // a refusal that follows a refusal is the same stop, it is counted once
                blocked = true;
                if (!waitingForQueue) {
                    ++report["blocked"];
                    waitingForQueue = true;
                }
            } else {
                Utils::logWarning("A send failed");
                return false;
            }
        }
        report["peak"] = std::max(report["peak"], report["sent"] - report["received"]);

        // the receiver consumes everything that was sent and grants credit as it goes
        const uint64_t consumeCount = report["sent"] - report["received"];
        if (consumeCount == 0) {
            // libzmq tells the writer about a freed queue slot only when it looks, so try again a bounded number of times in a row
            static constexpr uint64_t maximumStalledRounds = 10000000;
            ++stalledRounds;
            if (stalledRounds > maximumStalledRounds) {
                Utils::logWarning("The sender is stuck");
                return false;
            }
            continue;
        }
        stalledRounds = 0;
        for (uint64_t consumed = 0; consumed < consumeCount; ++consumed) {
            if (!receiveChunk(receiver, report)) {
                Utils::logWarning("A chunk did not decode");
                return false;
            }
            if (!hwmOnly && report["received"] % creditStep == 0) {
                if (!sendCredit(receiver, creditStep)) {
                    return false;
                }
                ++grantedMessageCount;
                ++report["credit"];
            }
        }

        // the sender takes the credit back
        while (receivedMessageCount < grantedMessageCount) {
            const uint64_t grantedCredit = receiveCredit(sender);
            if (grantedCredit == 0) {
                return false;
            }
            allowedCount += grantedCredit;
            ++receivedMessageCount;
        }
    }

    // transfer finished
    return true;
}
