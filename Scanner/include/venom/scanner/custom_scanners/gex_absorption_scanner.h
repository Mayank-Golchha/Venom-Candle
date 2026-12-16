#pragma once

#include "venom/scanner/realtime.h"

#include <mutex>

namespace vc::scanner::custom_scanners {

struct GexAbsorptionResult {
    std::vector<GexLevel> gexLevels;
    std::vector<AbsorptionSignal> signals;
};

// Finds the strongest positive and negative GEX strike levels per symbol,
// then checks the latest bounded orderflow window for directional absorption.
// Refresh GEX after REST chain updates; scan can run on each orderflow update.
class GexAbsorptionScanner {
public:
    explicit GexAbsorptionScanner(GexConfig gex = {}, AbsorptionConfig absorption = {});

    void refreshGex(const Universe& universe,
                    const MarketDataStore& market,
                    const OptionsData& options,
                    TimestampNs asOf = kNoTimestamp);

    [[nodiscard]] GexAbsorptionResult scan(
        const Universe& universe,
        const MarketDataStore& market,
        const OrderflowAnalyticsEngine& orderflow) const;

private:
    GexConfig m_gexConfig;
    AbsorptionDetectionEngine m_absorption;
    mutable std::mutex m_mutex;
    std::vector<GexLevel> m_levels;
};

} // namespace vc::scanner::custom_scanners
