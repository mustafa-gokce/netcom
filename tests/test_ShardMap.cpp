#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/CRC32.h"
#include "../patterns/include/ShardMap.h"

using namespace netcom;

class TestShardMap
{
public:
    /*
     * Shard map test fixture.
     */
    TestShardMap() = default;
    ~TestShardMap() = default;

    /*
     * Get the key of a number.
     */
    [[nodiscard]] static std::string getKey(const size_t number)
    {
        // expose the key
        return "account-" + std::to_string(number);
    }

    /*
     * Get the shard of every key of the first numbers, an empty name for a key without shard.
     */
    [[nodiscard]] static std::vector<std::string> getShards(const ShardMap::ShardMap &shardMap,
                                                            const size_t keyCount)
    {
        // look up one key after the other
        std::vector<std::string> shardNames;
        for (size_t number = 0; number < keyCount; ++number) {
            std::string shardName;
            if (!shardMap.getShard(getKey(number), shardName)) {
                shardName.clear();
            }
            shardNames.push_back(shardName);
        }

        // expose the shards
        return shardNames;
    }

    /*
     * Get the number of keys of every shard.
     */
    [[nodiscard]] static std::map<std::string, size_t> getKeyCounts(
        const std::vector<std::string> &shardNames)
    {
        // count the keys shard by shard
        std::map<std::string, size_t> keyCounts;
        std::for_each(shardNames.cbegin(),
                      shardNames.cend(),
                      [&keyCounts](const std::string &shardName) { ++keyCounts[shardName]; });

        // expose the counts
        return keyCounts;
    }

    /*
     * Get the difference between the largest and the smallest number of keys of a shard.
     */
    [[nodiscard]] static size_t getKeySpread(const std::map<std::string, size_t> &keyCounts)
    {
        // find the smallest and the largest count
        size_t smallestCount = std::numeric_limits<size_t>::max();
        size_t largestCount = 0;
        std::for_each(keyCounts.cbegin(),
                      keyCounts.cend(),
                      [&smallestCount,
                       &largestCount](const std::pair<const std::string, size_t> &keyCount) {
                          smallestCount = std::min(smallestCount, keyCount.second);
                          largestCount = std::max(largestCount, keyCount.second);
                      });

        // expose the spread
        return largestCount - smallestCount;
    }

    /*
     * Add the shards "shard-0" to "shard-<count - 1>".
     */
    static void addShards(ShardMap::ShardMap &shardMap, const size_t count)
    {
        // add one shard after the other
        for (size_t number = 0; number < count; ++number) {
            REQUIRE(shardMap.addShard("shard-" + std::to_string(number)));
        }
    }

    /*
     * Get the ring position of a CRC32 by the MurmurHash3 finalizer as the documentation describes it.
     */
    [[nodiscard]] static uint32_t getRingPosition(const uint32_t crc)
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
     * Get the ring position of a virtual node as the documentation describes it.
     */
    [[nodiscard]] static uint32_t getNodePosition(const uint32_t seed,
                                                  const std::string &shardName,
                                                  const uint32_t nodeIndex)
    {
        // join the seed, the name and the index with the most significant byte first
        static constexpr int highestShift = 24;
        static constexpr int bitsPerByte = 8;
        std::vector<uint8_t> bytes;
        for (int shift = highestShift; shift >= 0; shift -= bitsPerByte) {
            bytes.push_back(static_cast<uint8_t>(seed >> shift));
        }
        bytes.insert(bytes.end(), shardName.cbegin(), shardName.cend());
        for (int shift = highestShift; shift >= 0; shift -= bitsPerByte) {
            bytes.push_back(static_cast<uint8_t>(nodeIndex >> shift));
        }

        // expose the mixed CRC32 of the block
        return getRingPosition(CRC32::getCRC32(bytes.data(), bytes.size()));
    }

    /*
     * Get the ring position of a key as the documentation describes it.
     */
    [[nodiscard]] static uint32_t getKeyPosition(const std::string &key)
    {
        // expose the mixed CRC32 of the key
        return getRingPosition(
            CRC32::getCRC32(reinterpret_cast<const uint8_t *>(key.data()), key.size()));
    }

    // delete copy and move operators
    TestShardMap(const TestShardMap &other) = delete;
    TestShardMap &operator=(const TestShardMap &other) = delete;
    TestShardMap(TestShardMap &&other) noexcept = delete;
    TestShardMap &operator=(TestShardMap &&other) noexcept = delete;

protected:
    static constexpr uint32_t Seed = 7;             // seed of the rings
    static constexpr size_t VirtualNodeCount = 512; // virtual nodes of a shard
    static constexpr size_t KeyCount = 10000;       // keys of the stability tests
};

TEST_CASE_METHOD(TestShardMap, "Empty ring has no shard for a key", "[ShardMap][testEmpty]")
{
    // check a new ring (the output name stays as it was)
    ShardMap::ShardMap shardMap(Seed, VirtualNodeCount);
    REQUIRE(shardMap.getShardCount() == static_cast<size_t>(0));
    REQUIRE(shardMap.getVirtualNodeCount() == VirtualNodeCount);
    std::string shardName = "untouched";
    REQUIRE_FALSE(shardMap.getShard("key", shardName));
    REQUIRE(shardName == "untouched");

    // remove the last shard of a ring (it is empty again)
    REQUIRE(shardMap.addShard("a"));
    REQUIRE(shardMap.removeShard("a"));
    REQUIRE_FALSE(shardMap.getShard("key", shardName));
    REQUIRE(shardMap.getShardCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestShardMap,
                 "Adding a known shard and removing an unknown shard fail",
                 "[ShardMap][testAddRemove]")
{
    // add a shard twice
    ShardMap::ShardMap shardMap(Seed, VirtualNodeCount);
    REQUIRE(shardMap.addShard("a"));
    REQUIRE_FALSE(shardMap.addShard("a"));
    REQUIRE(shardMap.getShardCount() == static_cast<size_t>(1));

    // remove an unknown shard and a shard twice
    REQUIRE_FALSE(shardMap.removeShard("b"));
    REQUIRE(shardMap.removeShard("a"));
    REQUIRE_FALSE(shardMap.removeShard("a"));
    REQUIRE(shardMap.getShardCount() == static_cast<size_t>(0));

    // add the shard again after its removal
    REQUIRE(shardMap.addShard("a"));
    REQUIRE(shardMap.getShardCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestShardMap, "Single shard takes every key", "[ShardMap][testSingleShard]")
{
    // look up keys on a ring of one shard
    ShardMap::ShardMap shardMap(Seed, VirtualNodeCount);
    REQUIRE(shardMap.addShard("only"));
    const std::vector<std::string> shardNames = getShards(shardMap, 1000);
    REQUIRE(std::count(shardNames.cbegin(), shardNames.cend(), std::string("only"))
            == static_cast<std::ptrdiff_t>(1000));

    // look up the empty key
    std::string shardName;
    REQUIRE(shardMap.getShard("", shardName));
    REQUIRE(shardName == "only");
}

TEST_CASE_METHOD(TestShardMap,
                 "Virtual node count of zero becomes one",
                 "[ShardMap][testVirtualNodeLimit]")
{
    // build a ring of one node per shard
    ShardMap::ShardMap shardMap(Seed, 0);
    REQUIRE(shardMap.getVirtualNodeCount() == static_cast<size_t>(1));
    REQUIRE(shardMap.addShard("a"));
    REQUIRE(shardMap.addShard("b"));
    std::string shardName;
    REQUIRE(shardMap.getShard("key", shardName));
}

TEST_CASE_METHOD(TestShardMap,
                 "Key goes to the first node at or above its position and wraps around",
                 "[ShardMap][testRingPosition]")
{
    // place two shards with one node each at the documented positions
    ShardMap::ShardMap shardMap(Seed, 1);
    REQUIRE(shardMap.addShard("a"));
    REQUIRE(shardMap.addShard("b"));
    const uint32_t firstPosition = getNodePosition(Seed, "a", 0);
    const uint32_t secondPosition = getNodePosition(Seed, "b", 0);
    REQUIRE_FALSE(firstPosition == secondPosition);
    const uint32_t lowPosition = std::min(firstPosition, secondPosition);
    const uint32_t highPosition = std::max(firstPosition, secondPosition);
    const std::string earlyShardName = firstPosition < secondPosition ? "a" : "b";
    const std::string lateShardName = firstPosition < secondPosition ? "b" : "a";

    // classify many keys by their position
    size_t lowCount = 0;
    size_t middleCount = 0;
    size_t highCount = 0;
    for (size_t number = 0; number < 2000; ++number) {
        CAPTURE(number);
        const std::string key = getKey(number);
        const uint32_t keyPosition = getKeyPosition(key);
        std::string shardName;
        REQUIRE(shardMap.getShard(key, shardName));

        // take the first node for a key at or below it
        if (keyPosition <= lowPosition) {
            REQUIRE(shardName == earlyShardName);
            ++lowCount;
        }

        // take the second node for a key between the nodes
        else if (keyPosition <= highPosition) {
            REQUIRE(shardName == lateShardName);
            ++middleCount;
        }

        // wrap around to the first node for a key above the last node
        else {
            REQUIRE(shardName == earlyShardName);
            ++highCount;
        }
    }

    // check that every part of the ring was met (the wrap around included)
    REQUIRE(lowCount > static_cast<size_t>(0));
    REQUIRE(middleCount > static_cast<size_t>(0));
    REQUIRE(highCount > static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestShardMap,
                 "Ring places nodes and keys at the positions that Python computes",
                 "[ShardMap][testKnownShards]")
{
    // check positions that Python's zlib.crc32 and the finalizer give
    const std::string key = getKey(0);
    REQUIRE(CRC32::getCRC32(reinterpret_cast<const uint8_t *>(key.data()), key.size())
            == 0x0F4988A6U);
    REQUIRE(getKeyPosition(key) == static_cast<uint32_t>(0x0FDF6E49));
    REQUIRE(getNodePosition(Seed, "a", 0) == static_cast<uint32_t>(0x4D740613));

    // look up keys on a ring of three shards with 64 nodes each
    ShardMap::ShardMap shardMap(Seed, 64);
    REQUIRE(shardMap.addShard("a"));
    REQUIRE(shardMap.addShard("b"));
    REQUIRE(shardMap.addShard("c"));
    const std::vector<std::string> expectedShardNames
        = {"b", "a", "a", "c", "b", "c", "c", "c", "a", "a", "c", "a"};
    REQUIRE(getShards(shardMap, expectedShardNames.size()) == expectedShardNames);
}

TEST_CASE_METHOD(TestShardMap,
                 "Same seed and shards give the same shard for every key whatever the order",
                 "[ShardMap][testDeterminism]")
{
    // build two rings in opposite orders
    ShardMap::ShardMap firstShardMap(Seed, VirtualNodeCount);
    ShardMap::ShardMap secondShardMap(Seed, VirtualNodeCount);
    addShards(firstShardMap, 6);
    for (size_t number = 6; number > 0; --number) {
        REQUIRE(secondShardMap.addShard("shard-" + std::to_string(number - 1)));
    }
    REQUIRE(getShards(firstShardMap, KeyCount) == getShards(secondShardMap, KeyCount));

    // look up the same keys twice
    REQUIRE(getShards(firstShardMap, 100) == getShards(firstShardMap, 100));

    // build a ring of another seed (it differs)
    ShardMap::ShardMap otherShardMap(Seed + 1, VirtualNodeCount);
    addShards(otherShardMap, 6);
    REQUIRE_FALSE(getShards(firstShardMap, KeyCount) == getShards(otherShardMap, KeyCount));
}

TEST_CASE_METHOD(TestShardMap,
                 "Position of two shards goes to the smaller name and back after a removal",
                 "[ShardMap][testCollision]")
{
    // take two shard names that share a node position (found by a search over the CRC32)
    const std::string smallerShardName = "s1908290";
    const std::string largerShardName = "shard-fb8ae";
    REQUIRE(getNodePosition(Seed, smallerShardName, 0) == getNodePosition(Seed, largerShardName, 0));

    // add the shards to two rings of one node each in opposite orders
    ShardMap::ShardMap firstShardMap(Seed, 1);
    ShardMap::ShardMap secondShardMap(Seed, 1);
    REQUIRE(firstShardMap.addShard(smallerShardName));
    REQUIRE(firstShardMap.addShard(largerShardName));
    REQUIRE(secondShardMap.addShard(largerShardName));
    REQUIRE(secondShardMap.addShard(smallerShardName));
    const std::vector<std::string> smallerShardNames(100, smallerShardName);
    REQUIRE(getShards(firstShardMap, 100) == smallerShardNames);
    REQUIRE(getShards(secondShardMap, 100) == smallerShardNames);

    // remove the smaller shard (its position goes back to the larger one)
    REQUIRE(firstShardMap.removeShard(smallerShardName));
    REQUIRE(getShards(firstShardMap, 100) == std::vector<std::string>(100, largerShardName));

    // remove the larger shard (the smaller one keeps its position)
    REQUIRE(secondShardMap.removeShard(largerShardName));
    REQUIRE(getShards(secondShardMap, 100) == smallerShardNames);
}

TEST_CASE_METHOD(
    TestShardMap,
    "Adding one shard of n moves about one n-th of the keys and no key moves elsewhere",
    "[ShardMap][testAddStability]")
{
    // add an eleventh shard to ten
    ShardMap::ShardMap shardMap(Seed, VirtualNodeCount);
    addShards(shardMap, 10);
    const std::vector<std::string> beforeShardNames = getShards(shardMap, KeyCount);
    REQUIRE(shardMap.addShard("shard-10"));
    const std::vector<std::string> afterShardNames = getShards(shardMap, KeyCount);

    // move keys only to the new shard
    size_t movedCount = 0;
    for (size_t number = 0; number < KeyCount; ++number) {
        CAPTURE(number);
        if (beforeShardNames.at(number) != afterShardNames.at(number)) {
            REQUIRE(afterShardNames.at(number) == "shard-10");
            ++movedCount;
        }
    }

    // check about one eleventh of the keys (909 keys within 15 percent)
    WARN("moved " << movedCount << " of " << KeyCount << " keys to the eleventh shard");
    REQUIRE(movedCount > static_cast<size_t>(773));
    REQUIRE(movedCount < static_cast<size_t>(1045));
}

TEST_CASE_METHOD(TestShardMap,
                 "Removing a shard moves only its keys and adding it again undoes the removal",
                 "[ShardMap][testRemoveStability]")
{
    // remove shard 3 of eight
    ShardMap::ShardMap shardMap(Seed, VirtualNodeCount);
    addShards(shardMap, 8);
    const std::vector<std::string> beforeShardNames = getShards(shardMap, KeyCount);
    REQUIRE(shardMap.removeShard("shard-3"));
    const std::vector<std::string> afterShardNames = getShards(shardMap, KeyCount);

    // move only the keys of shard 3
    size_t movedCount = 0;
    for (size_t number = 0; number < KeyCount; ++number) {
        CAPTURE(number);
        if (beforeShardNames.at(number) == "shard-3") {
            REQUIRE_FALSE(afterShardNames.at(number) == "shard-3");
            ++movedCount;
        } else {
            REQUIRE(afterShardNames.at(number) == beforeShardNames.at(number));
        }
    }

    // check about one eighth of the keys (1250 keys within 15 percent)
    WARN("moved " << movedCount << " of " << KeyCount << " keys off the removed shard");
    REQUIRE(movedCount > static_cast<size_t>(1062));
    REQUIRE(movedCount < static_cast<size_t>(1438));

    // add the shard again (every key returns to its first shard)
    REQUIRE(shardMap.addShard("shard-3"));
    REQUIRE(getShards(shardMap, KeyCount) == beforeShardNames);
}

TEST_CASE_METHOD(TestShardMap, "Shards share the keys about evenly", "[ShardMap][testBalance]")
{
    // count the keys of four shards
    ShardMap::ShardMap shardMap(Seed, VirtualNodeCount);
    addShards(shardMap, 4);
    const std::map<std::string, size_t> keyCounts = getKeyCounts(getShards(shardMap, KeyCount));
    REQUIRE(keyCounts.size() == static_cast<size_t>(4));

    // check a quarter of the keys for every shard (2500 keys within 15 percent)
    std::for_each(keyCounts.cbegin(),
                  keyCounts.cend(),
                  [](const std::pair<const std::string, size_t> &keyCount) {
                      CAPTURE(keyCount.first);
                      REQUIRE(keyCount.second > static_cast<size_t>(2125));
                      REQUIRE(keyCount.second < static_cast<size_t>(2875));
                  });
}

TEST_CASE_METHOD(TestShardMap,
                 "More virtual nodes make the shares more even",
                 "[ShardMap][testVirtualNodes]")
{
    // measure the spread of four shards with 1, 16 and 256 nodes each
    const std::vector<size_t> nodeCounts = {1, 16, 256};
    std::vector<size_t> keySpreads;
    std::for_each(nodeCounts.cbegin(), nodeCounts.cend(), [&keySpreads](const size_t nodeCount) {
        ShardMap::ShardMap shardMap(Seed, nodeCount);
        addShards(shardMap, 4);
        keySpreads.push_back(getKeySpread(getKeyCounts(getShards(shardMap, KeyCount))));
    });

    // check that each step narrows the spread
    WARN("key spread of 1, 16 and 256 nodes: " << keySpreads.at(0) << ", " << keySpreads.at(1)
                                               << ", " << keySpreads.at(2));
    REQUIRE(keySpreads.at(1) < keySpreads.at(0));
    REQUIRE(keySpreads.at(2) < keySpreads.at(1));
}

TEST_CASE_METHOD(TestShardMap,
                 "Client and server rings of the same seed agree on every key",
                 "[ShardMap][testPeerExchange]")
{
    // let the client route by its ring and the server check the key against its own ring
    ShardMap::ShardMap clientShardMap(Seed, VirtualNodeCount);
    ShardMap::ShardMap serverShardMap(Seed, VirtualNodeCount);
    addShards(clientShardMap, 3);
    addShards(serverShardMap, 3);
    REQUIRE(getShards(clientShardMap, 500) == getShards(serverShardMap, 500));

    // remove a shard on the server (the rings disagree only on the keys of that shard)
    REQUIRE(serverShardMap.removeShard("shard-1"));
    const std::vector<std::string> clientShardNames = getShards(clientShardMap, 500);
    const std::vector<std::string> serverShardNames = getShards(serverShardMap, 500);
    for (size_t number = 0; number < clientShardNames.size(); ++number) {
        CAPTURE(number);
        REQUIRE((clientShardNames.at(number) == serverShardNames.at(number)
                 || clientShardNames.at(number) == "shard-1"));
    }
}
