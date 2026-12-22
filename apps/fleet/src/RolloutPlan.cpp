#include "../include/RolloutPlan.h"

#include <algorithm>

#include "../../../core/include/Utils.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetSettings.h"

namespace netcom::RolloutPlan {

namespace {

/*
 * Get the number of a site name such as site12, false for a text that is not the name of a site.
 */
bool getSiteNumber(const std::string_view siteName, size_t &siteNumber)
{
    // text must start with the site prefix
    if (siteName.substr(0, FleetDefinitions::SITE_NAME_PREFIX.size())
        != FleetDefinitions::SITE_NAME_PREFIX) {
        return false;
    }

    // number must lie in the sites of a fleet
    uint32_t number = 0;
    if (!Utils::parseUint32(siteName.substr(FleetDefinitions::SITE_NAME_PREFIX.size()), number)
        || number == 0 || number > FleetSettings::MAXIMUM_SITE_COUNT) {
        return false;
    }

    // only the written form of the name counts, so site01 and site0x1 are refused
    if (FleetDefinitions::getSiteName(number) != siteName) {
        return false;
    }

    // site number read successfully
    siteNumber = number;
    return true;
}

/*
 * Split a text at a separator into its parts, an empty text gives one empty part.
 */
std::vector<std::string_view> getParts(const std::string_view text, const std::string_view separator)
{
    // cut the text at every separator
    std::vector<std::string_view> parts;
    size_t partStart = 0;
    while (true) {
        const size_t separatorPosition = text.find(separator, partStart);
        if (separatorPosition == std::string_view::npos) {
            parts.push_back(text.substr(partStart));
            return parts;
        }
        parts.push_back(text.substr(partStart, separatorPosition - partStart));
        partStart = separatorPosition + separator.size();
    }
}

/*
 * Add the sites of a canary value such as site1+site2 to one wave.
 */
bool readCanary(const std::string_view value, RolloutWave &rolloutWave, std::string &errorText)
{
    // every part of the value is one site of the canary wave
    const std::vector<std::string_view> siteNames = getParts(value, "+");
    const std::vector<std::string_view>::const_iterator invalidSite
        = std::find_if(siteNames.cbegin(),
                       siteNames.cend(),
                       [&rolloutWave](const std::string_view siteName) {
                           // name must be a site, the duplicates are checked over the whole plan
                           size_t siteNumber = 0;
                           if (!getSiteNumber(siteName, siteNumber)) {
                               return true;
                           }
                           rolloutWave.siteNames.emplace_back(siteName);
                           return false;
                       });
    if (invalidSite != siteNames.cend()) {
        errorText = "The canary has \"" + std::string(*invalidSite)
                    + "\", which is not a site name";
        return false;
    }

    // canary read successfully
    return true;
}

/*
 * Add one wave per site of a waves value such as site2..site4 or site2.
 */
bool readWaveRange(const std::string_view value,
                   std::vector<RolloutWave> &rolloutWaves,
                   std::string &errorText)
{
    // value is a site or a range of sites
    static constexpr std::string_view rangeSeparator = "..";
    const std::vector<std::string_view> rangeEnds = getParts(value, rangeSeparator);
    static constexpr size_t mostRangeEnds = 2;
    if (rangeEnds.size() > mostRangeEnds) {
        errorText = "The waves \"" + std::string(value) + "\" are not a site or a range of sites";
        return false;
    }

    // both ends must be sites in their order
    size_t firstSiteNumber = 0;
    size_t lastSiteNumber = 0;
    if (!getSiteNumber(rangeEnds.front(), firstSiteNumber)
        || !getSiteNumber(rangeEnds.back(), lastSiteNumber)) {
        errorText = "The waves \"" + std::string(value) + "\" have a text that is not a site name";
        return false;
    }
    if (lastSiteNumber < firstSiteNumber) {
        errorText = "The waves \"" + std::string(value) + "\" are a reversed range";
        return false;
    }

    // one wave for every site of the range, named after its place
    for (size_t siteNumber = firstSiteNumber; siteNumber <= lastSiteNumber; ++siteNumber) {
        RolloutWave rolloutWave;
        rolloutWave.name = "wave " + std::to_string(siteNumber - firstSiteNumber + 1);
        rolloutWave.siteNames.push_back(FleetDefinitions::getSiteName(siteNumber));
        rolloutWaves.push_back(rolloutWave);
    }

    // waves read successfully
    return true;
}

} // namespace

RolloutPlan::RolloutPlan(const uint32_t haltPercent)
    : haltPercent(haltPercent)
    , rolloutWaves()
{}

bool RolloutPlan::parse(const std::string_view planText, std::string &errorText)
{
    // plan must name a wave
    if (planText.empty()) {
        errorText = "The plan is empty";
        return false;
    }

    // read the parts into new waves, the current ones stay until the whole plan is read
    static constexpr std::string_view canaryWord = "canary";
    static constexpr std::string_view wavesWord = "waves";
    std::vector<RolloutWave> planWaves;
    const std::vector<std::string_view> parts = getParts(planText, ",");
    const std::vector<std::string_view>::const_iterator invalidPart = std::find_if(
        parts.cbegin(), parts.cend(), [&planWaves, &errorText](const std::string_view part) {
            // part must be a word and its value
            const size_t colonPosition = part.find(':');
            if (colonPosition == std::string_view::npos) {
                errorText = "The part \"" + std::string(part) + "\" has no word and value";
                return true;
            }
            const std::string_view word = part.substr(0, colonPosition);
            const std::string_view value = part.substr(colonPosition + 1);

            // canary must be the first part, so it is the first wave
            if (word == canaryWord) {
                if (!planWaves.empty()) {
                    errorText = "The canary must be the first part of the plan";
                    return true;
                }
                RolloutWave rolloutWave;
                rolloutWave.name = std::string(canaryWord);
                if (!readCanary(value, rolloutWave, errorText)) {
                    return true;
                }
                planWaves.push_back(rolloutWave);
                return false;
            }

            // waves may come once, after the canary
            if (word == wavesWord) {
                const bool wavesRead = std::any_of(planWaves.cbegin(),
                                                   planWaves.cend(),
                                                   [](const RolloutWave &rolloutWave) {
                                                       // a wave that is not the canary comes from a waves part
                                                       return rolloutWave.name != canaryWord;
                                                   });
                if (wavesRead) {
                    errorText = "The plan has the waves part twice";
                    return true;
                }
                return !readWaveRange(value, planWaves, errorText);
            }

            // no other word exists
            errorText = "The part \"" + std::string(part) + "\" has the unknown word \""
                        + std::string(word) + "\"";
            return true;
        });
    if (invalidPart != parts.cend()) {
        return false;
    }

    // a site may be in one wave only
    std::vector<std::string> siteNames;
    std::for_each(planWaves.cbegin(),
                  planWaves.cend(),
                  [&siteNames](const RolloutWave &rolloutWave) {
                      // collect the sites of every wave
                      siteNames.insert(siteNames.end(),
                                       rolloutWave.siteNames.cbegin(),
                                       rolloutWave.siteNames.cend());
                  });
    std::sort(siteNames.begin(), siteNames.end());
    const std::vector<std::string>::const_iterator twiceSite = std::adjacent_find(siteNames.cbegin(),
                                                                                  siteNames.cend());
    if (twiceSite != siteNames.cend()) {
        errorText = "The site \"" + *twiceSite + "\" is in two waves";
        return false;
    }

    // plan read successfully
    this->rolloutWaves = planWaves;
    return true;
}

const std::vector<RolloutWave> &RolloutPlan::getRolloutWaves() const
{
    // expose the waves
    return this->rolloutWaves;
}

bool RolloutPlan::getWaveIndexWithSiteName(const std::string_view siteName, size_t &waveIndex) const
{
    // find the wave whose sites hold the site
    const std::vector<RolloutWave>::const_iterator rolloutWave
        = std::find_if(this->rolloutWaves.cbegin(),
                       this->rolloutWaves.cend(),
                       [siteName](const RolloutWave &wave) {
                           // compare every site of the wave
                           return std::find(wave.siteNames.cbegin(), wave.siteNames.cend(), siteName)
                                  != wave.siteNames.cend();
                       });
    if (rolloutWave == this->rolloutWaves.cend()) {
        return false;
    }

    // wave found successfully
    waveIndex = static_cast<size_t>(rolloutWave - this->rolloutWaves.cbegin());
    return true;
}

bool RolloutPlan::getHalted(const size_t deviceCount, const size_t failedCount) const
{
    // failed share must pass the halt percent, a share on the limit does not halt
    static constexpr uint64_t percentScale = 100;
    return static_cast<uint64_t>(failedCount) * percentScale
           > static_cast<uint64_t>(this->haltPercent) * static_cast<uint64_t>(deviceCount);
}

uint32_t RolloutPlan::getHaltPercent() const
{
    // expose the halt percent
    return this->haltPercent;
}

} // namespace netcom::RolloutPlan
