#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/RolloutPlan.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestRolloutPlan
{
public:
    /*
     * Rollout plan test fixture, the plan is pure.
     */
    TestRolloutPlan()
        : rolloutPlan(5)
    {}
    ~TestRolloutPlan() = default;

    // delete copy and move operators
    TestRolloutPlan(const TestRolloutPlan &other) = delete;
    TestRolloutPlan &operator=(const TestRolloutPlan &other) = delete;
    TestRolloutPlan(TestRolloutPlan &&other) noexcept = delete;
    TestRolloutPlan &operator=(TestRolloutPlan &&other) noexcept = delete;

protected:
    RolloutPlan::RolloutPlan rolloutPlan; // plan under test
};

TEST_CASE_METHOD(TestRolloutPlan,
                 "The plan canary:site1,waves:site2..site4 gives a canary and one wave per site",
                 "[RolloutPlan][testParse]")
{
    // the canary first, then one wave per site of the range
    std::string errorText;
    REQUIRE(rolloutPlan.parse("canary:site1,waves:site2..site4", errorText));
    REQUIRE(errorText.empty());
    const std::vector<RolloutPlan::RolloutWave> &rolloutWaves = rolloutPlan.getRolloutWaves();
    REQUIRE(rolloutWaves.size() == static_cast<size_t>(4));
    REQUIRE(rolloutWaves.at(0).name == "canary");
    REQUIRE(rolloutWaves.at(0).siteNames == std::vector<std::string>({"site1"}));
    REQUIRE(rolloutWaves.at(1).name == "wave 1");
    REQUIRE(rolloutWaves.at(1).siteNames == std::vector<std::string>({"site2"}));
    REQUIRE(rolloutWaves.at(2).name == "wave 2");
    REQUIRE(rolloutWaves.at(2).siteNames == std::vector<std::string>({"site3"}));
    REQUIRE(rolloutWaves.at(3).name == "wave 3");
    REQUIRE(rolloutWaves.at(3).siteNames == std::vector<std::string>({"site4"}));
    REQUIRE(rolloutPlan.getHaltPercent() == static_cast<uint32_t>(5));

    // a canary of two sites is one wave
    REQUIRE(rolloutPlan.parse("canary:site1+site7,waves:site2", errorText));
    REQUIRE(rolloutPlan.getRolloutWaves().size() == static_cast<size_t>(2));
    REQUIRE(rolloutPlan.getRolloutWaves().at(0).siteNames
            == std::vector<std::string>({"site1", "site7"}));
    REQUIRE(rolloutPlan.getRolloutWaves().at(1).siteNames == std::vector<std::string>({"site2"}));

    // a plan may have no canary or no waves
    REQUIRE(rolloutPlan.parse("waves:site3..site4", errorText));
    REQUIRE(rolloutPlan.getRolloutWaves().size() == static_cast<size_t>(2));
    REQUIRE(rolloutPlan.getRolloutWaves().at(0).name == "wave 1");
    REQUIRE(rolloutPlan.parse("canary:site9", errorText));
    REQUIRE(rolloutPlan.getRolloutWaves().size() == static_cast<size_t>(1));
    REQUIRE(rolloutPlan.getRolloutWaves().at(0).name == "canary");
}

TEST_CASE_METHOD(TestRolloutPlan,
                 "A site in two waves, a reversed range or an unknown word refuses the plan",
                 "[RolloutPlan][testParseErrors]")
{
    // a good plan is kept through every refused one
    std::string errorText;
    REQUIRE(rolloutPlan.parse("canary:site1,waves:site2..site3", errorText));

    // a site in two waves
    REQUIRE_FALSE(rolloutPlan.parse("canary:site2,waves:site1..site3", errorText));
    REQUIRE_FALSE(errorText.find("site2") == std::string::npos);
    REQUIRE_FALSE(rolloutPlan.parse("canary:site1+site1", errorText));

    // a reversed range
    REQUIRE_FALSE(rolloutPlan.parse("canary:site1,waves:site4..site2", errorText));
    REQUIRE_FALSE(errorText.find("reversed") == std::string::npos);

    // an unknown word, a part without a word and the parts out of their order or twice
    REQUIRE_FALSE(rolloutPlan.parse("canary:site1,stages:site2..site3", errorText));
    REQUIRE_FALSE(errorText.find("stages") == std::string::npos);
    REQUIRE_FALSE(rolloutPlan.parse("site1", errorText));
    REQUIRE_FALSE(rolloutPlan.parse("waves:site2,canary:site1", errorText));
    REQUIRE_FALSE(rolloutPlan.parse("waves:site2,waves:site3", errorText));
    REQUIRE_FALSE(rolloutPlan.parse("canary:site1,canary:site2", errorText));

    // names that are no sites, an empty value and an empty plan
    REQUIRE_FALSE(rolloutPlan.parse("canary:site0", errorText));
    REQUIRE_FALSE(rolloutPlan.parse("canary:site01", errorText));
    REQUIRE_FALSE(rolloutPlan.parse("canary:site1000", errorText));
    REQUIRE_FALSE(rolloutPlan.parse("canary:depot1", errorText));
    REQUIRE_FALSE(rolloutPlan.parse("canary:", errorText));
    REQUIRE_FALSE(rolloutPlan.parse("waves:site1..", errorText));
    REQUIRE_FALSE(rolloutPlan.parse("waves:site1..site2..site3", errorText));
    REQUIRE_FALSE(rolloutPlan.parse("canary:site1,", errorText));
    REQUIRE_FALSE(rolloutPlan.parse("", errorText));

    // the waves of the good plan stayed
    REQUIRE(rolloutPlan.getRolloutWaves().size() == static_cast<size_t>(3));
    REQUIRE(rolloutPlan.getRolloutWaves().at(2).siteNames == std::vector<std::string>({"site3"}));
}

TEST_CASE_METHOD(TestRolloutPlan,
                 "A site finds its wave and a site outside the plan finds none",
                 "[RolloutPlan][testWaveOfSite]")
{
    // every site of the plan has its wave
    std::string errorText;
    REQUIRE(rolloutPlan.parse("canary:site1+site5,waves:site2..site4", errorText));
    size_t waveIndex = 99;
    REQUIRE(rolloutPlan.getWaveIndexWithSiteName("site1", waveIndex));
    REQUIRE(waveIndex == static_cast<size_t>(0));
    REQUIRE(rolloutPlan.getWaveIndexWithSiteName("site5", waveIndex));
    REQUIRE(waveIndex == static_cast<size_t>(0));
    REQUIRE(rolloutPlan.getWaveIndexWithSiteName("site2", waveIndex));
    REQUIRE(waveIndex == static_cast<size_t>(1));
    REQUIRE(rolloutPlan.getWaveIndexWithSiteName("site4", waveIndex));
    REQUIRE(waveIndex == static_cast<size_t>(3));

    // a site outside the plan and a text that is no site find nothing and keep the index
    REQUIRE_FALSE(rolloutPlan.getWaveIndexWithSiteName("site6", waveIndex));
    REQUIRE_FALSE(rolloutPlan.getWaveIndexWithSiteName("site", waveIndex));
    REQUIRE_FALSE(rolloutPlan.getWaveIndexWithSiteName("", waveIndex));
    REQUIRE(waveIndex == static_cast<size_t>(3));
}

TEST_CASE_METHOD(TestRolloutPlan,
                 "A wave halts when its failed devices pass the halt percent, and not on the limit",
                 "[RolloutPlan][testHaltRule]")
{
    // 5 of 100 is the limit and goes on, 6 of 100 halts
    REQUIRE_FALSE(rolloutPlan.getHalted(100, 0));
    REQUIRE_FALSE(rolloutPlan.getHalted(100, 5));
    REQUIRE(rolloutPlan.getHalted(100, 6));

    // 1 of 20 is the limit too, 1 of 19 passes it
    REQUIRE_FALSE(rolloutPlan.getHalted(20, 1));
    REQUIRE(rolloutPlan.getHalted(19, 1));

    // a wave without devices never halts
    REQUIRE_FALSE(rolloutPlan.getHalted(0, 0));

    // a halt percent of 0 halts on the first failure, 100 never halts
    const RolloutPlan::RolloutPlan strictPlan(0);
    REQUIRE_FALSE(strictPlan.getHalted(40, 0));
    REQUIRE(strictPlan.getHalted(40, 1));
    const RolloutPlan::RolloutPlan lenientPlan(100);
    REQUIRE_FALSE(lenientPlan.getHalted(40, 40));
    REQUIRE(lenientPlan.getHaltPercent() == static_cast<uint32_t>(100));
}
