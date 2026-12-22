#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include <msgpack.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/Utils.h"

#if NETCOM_EXAMPLE_COUNTS_MALLOC
/*
 * NOTE: msgpack-c takes its zones and buffers from malloc and realloc, not from operator new.
 * The example counts the calls through the --wrap option of the GNU linker, which reaches the header-only code.
 */
extern "C" {
void *__real_malloc(size_t size);
void *__real_realloc(void *memory, size_t size);
void *__wrap_malloc(size_t size);
void *__wrap_realloc(void *memory, size_t size);
}
#endif

/*
 * Get the counter of the calls of malloc and realloc in the code of the example and of msgpack-c.
 */
[[nodiscard]] std::atomic<uint64_t> &getMallocCounter();

/*
 * Get the telemetry batch that every measurement packs or unpacks.
 */
[[nodiscard]] std::string getBatch();

/*
 * Get the allocations per message as text with two decimals.
 */
[[nodiscard]] std::string getRateText(uint64_t allocationCount, uint64_t messageCount);

/*
 * Print the allocations per message of one case, as a line or as a CSV line.
 */
void printRate(const std::string &caseName,
               uint64_t size,
               uint64_t allocationCount,
               uint64_t messageCount,
               bool csv);

/*
 * Count the allocations of unpacking every message into a fresh zone of the chunk size.
 */
[[nodiscard]] uint64_t countFreshZones(const std::string &batch,
                                       size_t chunkSize,
                                       uint64_t messageCount);

/*
 * Count the allocations of unpacking every message into one zone that is cleared between messages.
 */
[[nodiscard]] uint64_t countClearedZone(const std::string &batch, uint64_t messageCount);

/*
 * Count the allocations of packing every message into a fresh sbuffer of the initial size.
 */
[[nodiscard]] uint64_t countBuffers(const std::string &batch,
                                    size_t initialSize,
                                    uint64_t messageCount);

/*
 * Count the allocations of feeding every message through one unpacker of the initial buffer size.
 */
[[nodiscard]] uint64_t countUnpacker(const std::string &batch,
                                     size_t initialSize,
                                     uint64_t messageCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

#if NETCOM_EXAMPLE_COUNTS_MALLOC
void *__wrap_malloc(const size_t size)
{
    // count the call and let the C library allocate
    ++getMallocCounter();
    return __real_malloc(size);
}

void *__wrap_realloc(void *memory, const size_t size)
{
    // count the call and let the C library allocate
    ++getMallocCounter();
    return __real_realloc(memory, size);
}
#endif

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t defaultMessageCount = 1000;
    static constexpr uint64_t maximumMessageCount = 10000000;
    CommandLine::CommandLine commandLine("netcom_example_59_msgpack_tuning", "");
    commandLine.addNumberOption("--messages",
                                "COUNT",
                                "messages per case",
                                defaultMessageCount,
                                1,
                                maximumMessageCount);
    commandLine.addFlag("--csv", "print case,size,allocations_per_message lines for a chart");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    const uint64_t messageCount = commandLine.getNumber("--messages");
    const bool csv = commandLine.getFlag("--csv");

    // the counter needs the wrap of the GNU linker on Linux
    if (!NETCOM_EXAMPLE_COUNTS_MALLOC) {
        Utils::printLine("skipped: counting malloc needs the --wrap option of the GNU linker, "
                         "which the example uses "
                         "on Linux only");
        return CommonSettings::SUCCEEDED_EXIT_CODE;
    }

    // the default sizes of msgpack-c 9.0.0
    const std::string batch = getBatch();
    if (!csv) {
        Utils::printLine("MSGPACK_ZONE_CHUNK_SIZE " + std::to_string(MSGPACK_ZONE_CHUNK_SIZE)
                         + ", MSGPACK_SBUFFER_INIT_SIZE " + std::to_string(MSGPACK_SBUFFER_INIT_SIZE)
                         + ", MSGPACK_UNPACKER_INIT_BUFFER_SIZE "
                         + std::to_string(MSGPACK_UNPACKER_INIT_BUFFER_SIZE) + ", the batch "
                         + std::to_string(batch.size()) + " bytes, its object tree "
                         + std::to_string(msgpack::aligned_zone_size(
                             msgpack::unpack(batch.data(), batch.size()).get()))
                         + " bytes of zone");
    }
    if (csv) {
        Utils::printLine("case,size,allocations_per_message");
    }

    // a fresh zone per message needs more chunks the smaller they are
    static constexpr size_t smallChunkSize = 256;
    static constexpr size_t mediumChunkSize = 1024;
    static constexpr size_t largeChunkSize = 65536;
    const std::vector<size_t> chunkSizes = {smallChunkSize,
                                            mediumChunkSize,
                                            MSGPACK_ZONE_CHUNK_SIZE,
                                            largeChunkSize};
    std::vector<uint64_t> zoneCounts;
    for (size_t index = 0; index < chunkSizes.size(); ++index) {
        zoneCounts.push_back(countFreshZones(batch, chunkSizes[index], messageCount));
        printRate("fresh zone", chunkSizes[index], zoneCounts.back(), messageCount, csv);
    }

    // a cleared zone keeps its first chunk
    const uint64_t clearedCount = countClearedZone(batch, messageCount);
    printRate("cleared zone", MSGPACK_ZONE_CHUNK_SIZE, clearedCount, messageCount, csv);

    // a small sbuffer grows by realloc, a large one is one malloc
    static constexpr size_t smallBufferSize = 64;
    const uint64_t smallBufferCount = countBuffers(batch, smallBufferSize, messageCount);
    printRate("sbuffer", smallBufferSize, smallBufferCount, messageCount, csv);
    const uint64_t defaultBufferCount = countBuffers(batch, MSGPACK_SBUFFER_INIT_SIZE, messageCount);
    printRate("sbuffer", MSGPACK_SBUFFER_INIT_SIZE, defaultBufferCount, messageCount, csv);

    // one unpacker for every message reuses its buffer and needs a zone per message
    const uint64_t smallUnpackerCount = countUnpacker(batch, smallBufferSize, messageCount);
    printRate("unpacker", smallBufferSize, smallUnpackerCount, messageCount, csv);
    const uint64_t defaultUnpackerCount = countUnpacker(batch,
                                                        MSGPACK_UNPACKER_INIT_BUFFER_SIZE,
                                                        messageCount);
    printRate("unpacker", MSGPACK_UNPACKER_INIT_BUFFER_SIZE, defaultUnpackerCount, messageCount, csv);

    // the counts must order as the sizes do
    const bool zonesOrdered = zoneCounts[0] > zoneCounts[2] && zoneCounts[1] >= zoneCounts[2]
                              && zoneCounts[2] == messageCount && zoneCounts[3] == messageCount;
    const bool clearedReused = clearedCount == 0;
    const bool buffersOrdered = smallBufferCount > defaultBufferCount
                                && defaultBufferCount == messageCount;
    if (!zonesOrdered || !clearedReused || !buffersOrdered
        || smallUnpackerCount < defaultUnpackerCount) {
        Utils::printLine("FAIL the allocation counts do not follow the sizes");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    if (!csv) {
        Utils::printLine(
            "PASS the counts follow the sizes: smaller chunks and buffers allocate more often");
    }
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

std::atomic<uint64_t> &getMallocCounter()
{
    // the counter lives until the end of the program
    static std::atomic<uint64_t> mallocCounter(0);

    // expose the counter
    return mallocCounter;
}

std::string getBatch()
{
    // a device name and 40 samples of kind, sensor name, value and quality
    static constexpr uint32_t sampleCount = 40;
    static constexpr uint32_t sampleFieldCount = 4;
    static constexpr double sampleStep = 0.25;
    static constexpr uint32_t batchFieldCount = 2;
    msgpack::sbuffer buffer;
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_array(batchFieldCount);
    packer.pack(std::string("site1.dev0001"));
    packer.pack_array(sampleCount);
    for (uint32_t index = 0; index < sampleCount; ++index) {
        packer.pack_array(sampleFieldCount);
        packer.pack(index);
        packer.pack(std::string("temperature-") + std::to_string(index));
        packer.pack(static_cast<double>(index) * sampleStep);
        packer.pack(true);
    }
    return std::string(buffer.data(), buffer.size());
}

std::string getRateText(const uint64_t allocationCount, const uint64_t messageCount)
{
    // two decimals of the quotient
    static constexpr uint64_t hundred = 100;
    const uint64_t hundredths = allocationCount * hundred / messageCount;
    const std::string fraction = std::to_string(hundredths % hundred);
    return std::to_string(hundredths / hundred) + "." + (fraction.size() == 1 ? "0" : "")
           + fraction;
}

void printRate(const std::string &caseName,
               const uint64_t size,
               const uint64_t allocationCount,
               const uint64_t messageCount,
               const bool csv)
{
    using namespace netcom;

    // print the CSV line
    if (csv) {
        Utils::printLine(caseName + "," + std::to_string(size) + ","
                         + getRateText(allocationCount, messageCount));
        return;
    }

    // print the readable line
    Utils::printLine(caseName + " of " + std::to_string(size) + " bytes: "
                     + getRateText(allocationCount, messageCount) + " allocations per message");
}

uint64_t countFreshZones(const std::string &batch,
                         const size_t chunkSize,
                         const uint64_t messageCount)
{
    // unpack every message into a zone of its own
    const uint64_t startCount = getMallocCounter().load();
    for (uint64_t index = 0; index < messageCount; ++index) {
        msgpack::zone zone(chunkSize);
        [[maybe_unused]] const msgpack::object object = msgpack::unpack(zone,
                                                                        batch.data(),
                                                                        batch.size());
    }
    return getMallocCounter().load() - startCount;
}

uint64_t countClearedZone(const std::string &batch, const uint64_t messageCount)
{
    // the first message takes the chunk, the later ones reuse it
    msgpack::zone zone;
    [[maybe_unused]] const msgpack::object firstObject = msgpack::unpack(zone,
                                                                         batch.data(),
                                                                         batch.size());
    zone.clear();
    const uint64_t startCount = getMallocCounter().load();
    for (uint64_t index = 0; index < messageCount; ++index) {
        [[maybe_unused]] const msgpack::object object = msgpack::unpack(zone,
                                                                        batch.data(),
                                                                        batch.size());
        zone.clear();
    }
    return getMallocCounter().load() - startCount;
}

uint64_t countBuffers(const std::string &batch,
                      const size_t initialSize,
                      const uint64_t messageCount)
{
    // pack the object tree of the batch into a buffer of its own per message
    msgpack::zone zone;
    const msgpack::object object = msgpack::unpack(zone, batch.data(), batch.size());
    const uint64_t startCount = getMallocCounter().load();
    for (uint64_t index = 0; index < messageCount; ++index) {
        msgpack::sbuffer buffer(initialSize);
        msgpack::pack(buffer, object);
    }
    return getMallocCounter().load() - startCount;
}

uint64_t countUnpacker(const std::string &batch,
                       const size_t initialSize,
                       const uint64_t messageCount)
{
    // feed every message through one unpacker
    msgpack::unpacker unpacker(nullptr, nullptr, initialSize);
    msgpack::object_handle handle;
    const uint64_t startCount = getMallocCounter().load();
    for (uint64_t index = 0; index < messageCount; ++index) {
        unpacker.reserve_buffer(batch.size());
        std::copy(batch.cbegin(), batch.cend(), unpacker.buffer());
        unpacker.buffer_consumed(batch.size());
        [[maybe_unused]] const bool parsed = unpacker.next(handle);
    }
    return getMallocCounter().load() - startCount;
}
