#ifndef NETCOM_ROLLOUT_PLAN_H
#define NETCOM_ROLLOUT_PLAN_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace netcom::RolloutPlan {

/*
 * Wave of a rollout: its name and its sites.
 */
struct RolloutWave
{
    std::string name;                   // canary or wave N
    std::vector<std::string> siteNames; // sites of the wave
};

class RolloutPlan final
{
public:
    /*
     * The staged plan of a rollout, without sockets: a canary wave, then waves, and the halt rule.
     * The plan text is "canary:SITE[+SITE...],waves:SITE..SITE", such as canary:site1,waves:site2..site4.
     * That plan makes site1 the canary and one wave for each of site2, site3 and site4.
     * A site may be in one wave only.
     * A wave halts the rollout when its failed devices pass the halt percent of its devices.
     */
    explicit RolloutPlan(uint32_t haltPercent);
    ~RolloutPlan() = default;

    // default copy constructor and copy assignment operator
    RolloutPlan(const RolloutPlan &) = default;
    RolloutPlan &operator=(const RolloutPlan &) = default;

    // default move constructor and move assignment operator
    RolloutPlan(RolloutPlan &&) = default;
    RolloutPlan &operator=(RolloutPlan &&) = default;

public:
    /*
     * Read the waves of a plan text, all of them or none; false with the reason in the error text.
     */
    [[nodiscard]] bool parse(std::string_view planText, std::string &errorText);

    /*
     * Get the waves in their order.
     */
    [[nodiscard]] const std::vector<RolloutWave> &getRolloutWaves() const;

    /*
     * Get the index of the wave with a site, false for a site outside the plan.
     */
    [[nodiscard]] bool getWaveIndexWithSiteName(std::string_view siteName, size_t &waveIndex) const;

    /*
     * Get whether a wave with these counts halts the rollout: its failed devices above the halt percent.
     */
    [[nodiscard]] bool getHalted(size_t deviceCount, size_t failedCount) const;

    /*
     * Get the halt percent.
     */
    [[nodiscard]] uint32_t getHaltPercent() const;

private:
    uint32_t haltPercent;                  // failed percent of a wave that halts the rollout
    std::vector<RolloutWave> rolloutWaves; // waves in their order
};

} // namespace netcom::RolloutPlan

#endif // NETCOM_ROLLOUT_PLAN_H
