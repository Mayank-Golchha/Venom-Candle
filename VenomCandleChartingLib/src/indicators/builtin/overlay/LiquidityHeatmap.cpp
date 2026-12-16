#include "indicators/builtin/overlay/LiquidityHeatmap.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

#include "data/CandleSeries.h"

namespace vc {
namespace {
constexpr std::size_t kMaxBinsPerColumn = 128;
}

LiquidityHeatmap::LiquidityHeatmap()
{
    addFloatParam("Price resolution", &m_resolution, 0.0001f, 1000.0f, "%.4f");
    addIntParam("Depth profile width (px)", &m_profileWidth, 40, 240);
    addColorParam("Bid liquidity", &m_bidColor);
    addColorParam("Ask liquidity", &m_askColor);
    addColorParam("Liquidity POC", &m_pocColor);
    addBoolParam("Show heatmap", &m_showCells);
    addBoolParam("Show depth profile", &m_showProfile);
    addBoolParam("Show POC", &m_showPoc);
    addBoolParam("Show liquidity walls", &m_showWalls);
    addBoolParam("Show book pressure", &m_showPressure);
    addFloatParam("Wall threshold (standard deviations)", &m_wallSigma, 0.1f, 5.0f, "%.1f");
    addFloatParam("Heatmap opacity", &m_opacity, 0.05f, 1.0f, "%.2f");
    addFloatParam("Intensity contrast", &m_intensity, 0.25f, 2.5f, "%.2f");
    addDoubleParam("Minimum liquidity", &m_minLiquidity, 0.0, 1000000000.0, "%.0f");
    addIntParam("Staleness limit (seconds)", &m_stalenessSeconds, 1, 120);
    addIntParam("Historical persistence (columns)", &m_historicalPersistence, 100, 25000);
    addIntParam("Maximum visible depth", &m_maxVisibleDepth, 10, 512);
    addIntParam("Time resolution (ms)", &m_timeResolutionMs, 50, 5000);
    addBoolParam("Show bid / ask separately", &m_showBidAskSeparately);
    addBoolParam("Show price trace", &m_showPriceTrace);
    addColorParam("Price trace", &m_priceTraceColor);
}

void LiquidityHeatmap::setActiveSymbol(std::string_view symbol)
{
    if (symbol == m_activeSymbol) return;
    m_activeSymbol.assign(symbol);
    m_history.clear();
    m_profileWeights.clear();
    m_profileTracking = profileFeaturesEnabled();
    m_rebuildProfile = m_profileTracking;
    m_snapshotBins.clear();
    m_totalSeconds = 0.0;
    m_historyResolution = m_resolution;
    m_lastSample = {};
    m_cachedDepthRevision = ~std::uint64_t{0};
    m_historyEvents.clear();
    m_lastBuiltFirst = m_lastBuiltLast = ~std::size_t{0};
    m_lastBuiltFirstTime = m_lastBuiltLastTime = m_lastBuiltCurrentTime = 0;
    m_lastBuiltDepthRevision = ~std::uint64_t{0};
    m_pending = {};
    m_hasPending = true;
    invalidate();
}

void LiquidityHeatmap::invalidate() noexcept
{
    OverlayIndicator::invalidate();
}

void LiquidityHeatmap::onSettingsChanged()
{
    m_resolution = std::max(m_resolution, 0.0001f);
    m_profileWidth = std::clamp(m_profileWidth, 40, 240);
    m_wallSigma = std::clamp(m_wallSigma, 0.1f, 5.0f);
    m_opacity = std::clamp(m_opacity, 0.05f, 1.0f);
    m_intensity = std::clamp(m_intensity, 0.25f, 2.5f);
    m_minLiquidity = std::max(0.0, m_minLiquidity);
    m_stalenessSeconds = std::clamp(m_stalenessSeconds, 1, 120);
    m_historicalPersistence = std::clamp(m_historicalPersistence, 100, 25000);
    m_maxVisibleDepth = std::clamp(m_maxVisibleDepth, 10, 512);
    m_timeResolutionMs = std::clamp(m_timeResolutionMs, 50, 5000);
    m_lastBuiltFirst = m_lastBuiltLast = ~std::size_t{0};
    if (profileFeaturesEnabled() != m_profileTracking) {
        m_profileTracking = profileFeaturesEnabled();
        m_profileWeights.clear();
        m_rebuildProfile = m_profileTracking;
    }
}

void LiquidityHeatmap::updateVisibleRange(const CandleSeries& series, const FootprintView& footprints,
                                          const MarketDepthView& depth, std::size_t first,
                                          std::size_t last)
{
    (void)footprints;
    if (series.empty() || first >= series.size()) {
        m_pending = {};
        m_hasPending = true;
        m_lastBuiltFirst = m_lastBuiltLast = ~std::size_t{0};
        return;
    }
    last = std::min(last, series.size() - 1);
    if (last < first) last = first;

    const TimestampNs firstTime = series[first].openTime;
    const TimestampNs candleEnd = series[last].openTime + series.timeframe().nanoseconds();
    const TimestampNs lastTime = depth.updateTime() > 0
        ? std::min(candleEnd, depth.updateTime()) : candleEnd;
    const TimestampNs historySpan = series.timeframe().nanoseconds()
        * static_cast<TimestampNs>(m_historicalPersistence);
    const TimestampNs historyFirstTime = std::max(firstTime, lastTime - historySpan);
    const TimestampNs staleNs = heatmapStalenessNs();
    const TimestampNs now = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    const bool viewChanged = m_lastBuiltFirst != first || m_lastBuiltLast != last
        || m_lastBuiltFirstTime != series[first].openTime
        || m_lastBuiltLastTime != series[last].openTime
        || m_lastBuiltCurrentTime != series.back().openTime;
    if (!viewChanged && m_lastBuiltDepthRevision == depth.revision()) return;
    depth.readRangeSeededChanges(historyFirstTime, lastTime, m_historyEvents);

    struct ActiveLevel { double bid = 0.0, ask = 0.0; TimestampNs since = 0; };
    struct ProfileWeight { double bidTime = 0.0, askTime = 0.0; };
    std::map<std::int64_t, ActiveLevel> active;
    std::map<TimestampNs, LiquidityHeatmapColumn> built;
    std::map<std::int64_t, ProfileWeight> profileWeights;
    TimestampNs lastHeartbeat = 0;
    double maxCell = 0.0;
    const double resolution = std::max<double>(m_resolution, 1e-9);

    const auto closeLevel = [&](std::int64_t bin, const ActiveLevel& state, TimestampNs end) {
        if (end <= state.since || (state.bid <= 0.0 && state.ask <= 0.0)) return;
        const TimestampNs start = std::max(state.since, historyFirstTime);
        end = std::min(end, lastTime);
        if (end <= start) return;
        const double low = static_cast<double>(bin) * resolution;
        const double seconds = static_cast<double>(end - start) / 1e9;
        auto& cell = built[start].cells.emplace_back();
        cell.startTime = start;
        cell.endTime = end;
        cell.lowPrice = low;
        cell.highPrice = low + resolution;
        cell.bidAverage = state.bid;
        cell.askAverage = state.ask;
        maxCell = std::max(maxCell, state.bid + state.ask);
        auto& weight = profileWeights[bin];
        weight.bidTime += state.bid * seconds;
        weight.askTime += state.ask * seconds;
    };

    const auto expireAll = [&](TimestampNs at) {
        for (const auto& [bin, state] : active) closeLevel(bin, state, at);
        active.clear();
    };

    for (const auto& event : m_historyEvents) {
        if (event.timestamp > now || event.timestamp > lastTime + staleNs) break;
        if (lastHeartbeat > 0 && event.timestamp - lastHeartbeat > staleNs) {
            expireAll(lastHeartbeat + staleNs);
            lastHeartbeat = 0;
        }

        if (event.reset) {
            expireAll(event.timestamp);
            continue;
        }

        if (event.heartbeat && event.price <= 0.0) {
            lastHeartbeat = event.timestamp;
            continue;
        }

        if (event.price <= 0.0) continue;
        const auto bin = static_cast<std::int64_t>(std::floor(event.price / resolution));
        auto found = active.find(bin);
        const double bid = std::max(0.0, event.bidSize);
        const double ask = std::max(0.0, event.askSize);

        if (event.heartbeat) {
            if (found == active.end()) {
                if (bid > 0.0 || ask > 0.0) active[bin] = {bid, ask, event.timestamp};
            } else if (found->second.bid != bid || found->second.ask != ask) {
                closeLevel(bin, found->second, event.timestamp);
                active.erase(found);
                if (bid > 0.0 || ask > 0.0) active[bin] = {bid, ask, event.timestamp};
            }
            continue;
        }

        if (found != active.end()) {
            closeLevel(bin, found->second, event.timestamp);
            active.erase(found);
        }
        if (bid > 0.0 || ask > 0.0) active[bin] = {bid, ask, event.timestamp};
    }

    const TimestampNs freshUntil = lastHeartbeat > 0
        ? std::min(now, lastHeartbeat + staleNs) : now;
    expireAll(std::min(lastTime, freshUntil));

    PendingState next;
    next.columns.reserve(built.size());
    for (auto& [time, column] : built) {
        column.time = time;
        for (auto& cell : column.cells) {
            const double total = cell.bidAverage + cell.askAverage;
            cell.bidShare = total > 0.0 ? static_cast<float>(cell.bidAverage / total) : 0.5f;
            cell.intensity = maxCell > 0.0
                ? static_cast<float>(std::sqrt(std::log1p(total) / std::log1p(maxCell))) : 0.0f;
        }
        next.columns.push_back(std::move(column));
    }
    next.maxCell = maxCell;

    const double visibleSeconds = std::max(1e-9, static_cast<double>(lastTime - historyFirstTime) / 1e9);
    if (m_profileTracking) {
        next.profile.reserve(profileWeights.size());
        double maxLiquidity = 0.0;
        for (const auto& [bin, weight] : profileWeights) {
            const double low = static_cast<double>(bin) * resolution;
            const double bid = weight.bidTime / visibleSeconds;
            const double ask = weight.askTime / visibleSeconds;
            next.profile.push_back({low, low + resolution, bid, ask});
            if (bid + ask > maxLiquidity) {
                maxLiquidity = bid + ask;
                next.pocPrice = low + resolution * 0.5;
            }
        }
    }

    const auto levels = depth.levels();
    if (m_showPressure && !levels.empty()) {
        double low = std::numeric_limits<double>::max();
        double high = std::numeric_limits<double>::lowest();
        for (std::size_t i = first; i <= last; ++i) {
            low = std::min(low, series[i].low);
            high = std::max(high, series[i].high);
        }
        double bid = 0.0, ask = 0.0;
        for (const auto& level : levels) {
            if (level.price < low || level.price > high) continue;
            bid += level.bidSize;
            ask += level.askSize;
        }
        if (bid + ask > 0.0) {
            next.bidPressure = bid / (bid + ask);
            next.hasPressure = true;
        }
    }

    m_lastBuiltFirst = first;
    m_lastBuiltLast = last;
    m_lastBuiltFirstTime = series[first].openTime;
    m_lastBuiltLastTime = series[last].openTime;
    m_lastBuiltCurrentTime = series.back().openTime;
    m_lastBuiltDepthRevision = depth.revision();
    m_pending = std::move(next);
    m_hasPending = true;
}
void LiquidityHeatmap::commitVisibleRange()
{
    if (!m_hasPending) return;
    m_columns = std::move(m_pending.columns);
    m_profile = std::move(m_pending.profile);
    m_maxCell = m_pending.maxCell;
    m_pocPrice = m_pending.pocPrice;
    m_bidPressure = m_pending.bidPressure;
    m_hasPressure = m_pending.hasPressure;
    m_pending = {};
    m_hasPending = false;
}

} // namespace vc
