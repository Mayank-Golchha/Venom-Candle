#include "venom/scanner/custom_scanners/gex_absorption_scanner.h"

namespace vc::scanner::custom_scanners {

GexAbsorptionScanner::GexAbsorptionScanner(GexConfig gex, AbsorptionConfig absorption)
    : m_gexConfig(gex), m_absorption(absorption) {}

void GexAbsorptionScanner::refreshGex(const Universe& universe,
                                     const MarketDataStore& market,
                                     const OptionsData& options,
                                     TimestampNs asOf)
{
    auto refreshed = gexLevels(universe, 1, options, market, m_gexConfig, asOf);
    std::lock_guard lock(m_mutex);
    m_levels = std::move(refreshed);
}

GexAbsorptionResult GexAbsorptionScanner::scan(
    const Universe& universe, const MarketDataStore& market,
    const OrderflowAnalyticsEngine& orderflow) const
{
    GexAbsorptionResult result;
    {
        std::lock_guard lock(m_mutex);
        result.gexLevels = m_levels;
    }
    const auto levels = marketLevels(result.gexLevels);
    result.signals = m_absorption.isAbsorption(universe, market, orderflow, levels);
    return result;
}

} // namespace vc::scanner::custom_scanners
