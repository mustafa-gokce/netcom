#include "../include/ShardMap.h"

#include <algorithm>
#include <vector>

#include "../../core/include/CRC32.h"
#include "../../core/include/Utils.h"

namespace netcom::ShardMap {

namespace {

/*
 * Get the four bytes of a number, the most significant first, the same on every platform.
 */
[[nodiscard]] std::vector<uint8_t> getNumberBytes(const uint32_t number)
{
    // split the number
    static constexpr size_t bytesPerNumber = 4;
    static constexpr size_t bitsPerByte = 8;
    std::vector<uint8_t> bytes(bytesPerNumber, 0);
    for (size_t index = 0; index < bytesPerNumber; ++index) {
        bytes[index] = static_cast<uint8_t>(number >> (bitsPerByte * (bytesPerNumber - 1 - index)));
    }

    // expose the bytes
    return bytes;
}

/*
 * Get the ring position of a CRC32 through the MurmurHash3 finalizer, which mixes every bit.
 * The CRC32 alone is linear, the nodes of one shard would form a pattern with uneven shares.
 */
[[nodiscard]] uint32_t getRingPosition(const uint32_t crc)
{
    // mix the bits of the CRC32
    static constexpr uint32_t firstShift = 16;
    static constexpr uint32_t secondShift = 13;
    static constexpr uint32_t firstMultiplier = 0x85EBCA6B;
    static constexpr uint32_t secondMultiplier = 0xC2B2AE35;
    uint32_t position = crc;
    position ^= position >> firstShift;
    position *= firstMultiplier;
    position ^= position >> secondShift;
    position *= secondMultiplier;
    position ^= position >> firstShift;

    // expose the position
    return position;
}

/*
 * Get the ring position of a virtual node from the CRC32 of the seed, shard name and node index.
 */
[[nodiscard]] uint32_t getNodePosition(const uint32_t seed,
                                       const std::string &shardName,
                                       const uint32_t nodeIndex)
{
    // run the CRC32 over the three parts as one block
    const std::vector<uint8_t> seedBytes = getNumberBytes(seed);
    const std::vector<uint8_t> indexBytes = getNumberBytes(nodeIndex);
    uint32_t crc = CRC32::getCRC32(seedBytes.data(), seedBytes.size());
    crc = CRC32::getCRC32(crc,
                          reinterpret_cast<const uint8_t *>(shardName.data()),
                          shardName.size());
    crc = CRC32::getCRC32(crc, indexBytes.data(), indexBytes.size());

    // expose the position
    return getRingPosition(crc);
}

} // namespace

ShardMap::ShardMap(const uint32_t seed, const size_t virtualNodeCount)
    : seed(seed)
    , virtualNodeCount(std::max(virtualNodeCount, static_cast<size_t>(1)))
    , ring()
    , shardNames()
{
    // warn the user about a virtual node count below one
    if (this->virtualNodeCount != virtualNodeCount) {
        Utils::logWarning("ShardMap takes 1 virtual node in place of 0");
    }
}

ShardMap::~ShardMap() {}

bool ShardMap::addShard(const std::string &shardName)
{
    // shard must be new
    if (this->shardNames.find(shardName) != this->shardNames.cend()) {
        return false;
    }

    // place the shard on the ring
    this->shardNames.insert(shardName);
    this->addNodes(shardName);

    // shard added successfully
    return true;
}

bool ShardMap::removeShard(const std::string &shardName)
{
    // shard must be known
    if (this->shardNames.find(shardName) == this->shardNames.cend()) {
        return false;
    }

    /*
     * Build the ring again from the other shards.
     * A position that the shard took from another shard goes back to that shard.
     */
    this->shardNames.erase(shardName);
    this->ring.clear();
    std::for_each(this->shardNames.cbegin(),
                  this->shardNames.cend(),
                  [this](const std::string &otherShardName) { this->addNodes(otherShardName); });

    // shard removed successfully
    return true;
}

bool ShardMap::getShard(const std::string_view key, std::string &shardName) const
{
    // ring must hold a node
    if (this->ring.empty()) {
        return false;
    }

    // find the first node at or above the position of the key
    const uint32_t keyPosition = getRingPosition(
        CRC32::getCRC32(reinterpret_cast<const uint8_t *>(key.data()), key.size()));
    std::map<uint32_t, std::string>::const_iterator iterator = this->ring.lower_bound(keyPosition);

    // wrap around to the first node after the last one
    if (iterator == this->ring.cend()) {
        iterator = this->ring.cbegin();
    }

    // expose the shard
    shardName = iterator->second;
    return true;
}

size_t ShardMap::getShardCount() const
{
    // expose the number of shards
    return this->shardNames.size();
}

size_t ShardMap::getVirtualNodeCount() const
{
    // expose the number of virtual nodes of a shard
    return this->virtualNodeCount;
}

void ShardMap::addNodes(const std::string &shardName)
{
    // iterate over the virtual nodes of the shard
    for (size_t nodeIndex = 0; nodeIndex < this->virtualNodeCount; ++nodeIndex) {
        // place the node on a free position
        const uint32_t position = getNodePosition(this->seed,
                                                  shardName,
                                                  static_cast<uint32_t>(nodeIndex));
        const std::map<uint32_t, std::string>::iterator &iterator = this->ring.find(position);
        if (iterator == this->ring.end()) {
            this->ring.emplace(position, shardName);
            continue;
        }

        // give a shared position to the smaller name
        iterator->second = std::min(iterator->second, shardName);
    }
}

} // namespace netcom::ShardMap
