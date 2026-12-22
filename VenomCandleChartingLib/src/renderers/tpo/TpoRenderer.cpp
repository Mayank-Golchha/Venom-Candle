#include "renderers/tpo/TpoRenderer.h"

#include <algorithm>
#include <cmath>
#include <cfloat>
#include <cstdio>

#include <imgui.h>

#include "charts/Chart.h"
#include "charts/ChartLayout.h"
#include "data/TpoProfile.h"

namespace vc {
namespace {
void drawCompactCandle(ImDrawList* draw, const ChartViewport& view, const Candle& candle,
                       float center, float width)
{
    const float high = static_cast<float>(view.yForPrice(candle.high));
    const float low = static_cast<float>(view.yForPrice(candle.low));
    const float open = static_cast<float>(view.yForPrice(candle.open));
    const float close = static_cast<float>(view.yForPrice(candle.close));
    const ImU32 color = candle.bullish() ? IM_COL32(184, 155, 99, 235) : IM_COL32(135, 103, 76, 235);
    draw->AddLine({center, high}, {center, std::max(low, high + 1.0f)}, color);
    const float half = std::max(0.5f, width * 0.35f);
    draw->AddRectFilled({center - half, std::min(open, close)},
                        {center + half, std::max(std::max(open, close), std::min(open, close) + 1.0f)}, color);
}
}

void TpoRenderer::draw(ImDrawList* draw, const Chart& chart, const ChartLayout& layout)
{
    const auto store = chart.tpoMinuteStore();
    const auto& series = chart.series();
    const auto& view = chart.viewport();
    if (!draw || !store || series.empty() || layout.plot.empty()) return;
    const auto [first, last] = view.visibleBaseRange(series.size());
    const auto duration = chart.config().timeframe.nanoseconds();
    const auto end = series[last].openTime + duration;
    const ImVec2 top{static_cast<float>(layout.plot.x), static_cast<float>(layout.plot.y)};
    const ImVec2 bottom{static_cast<float>(layout.plot.right()), static_cast<float>(layout.plot.bottom())};
    draw->PushClipRect(top, bottom, true);
    if (chart.config().timeframe.secondsCount() < 60 || chart.config().timeframe.secondsCount() % 60 != 0) {
        draw->AddText({top.x + 12, top.y + 12}, IM_COL32(210, 190, 155, 255),
                      "TPO requires a whole-minute timeframe");
        draw->PopClipRect();
        return;
    }
    const float slotWidth = static_cast<float>(view.pixelsPerCandle());
    // Below pixel resolution, combine adjacent candles just as the candle
    // renderer does. Keep a visible price range instead of dropping the chart.
    if (slotWidth < 1.5f) {
        const auto level = series.lodLevelForPixelsPerCandle(slotWidth, 2.0);
        const auto group = CandleSeries::lodGroupSize(level);
        const auto& candles = series.lodCandles(level);
        const auto final = std::min(last / group, candles.size() - 1);
        for (std::size_t i = first / group; i <= final; ++i) {
            const float center = static_cast<float>(view.xForIndex(
                static_cast<double>(i * group) + static_cast<double>(group) * 0.5));
            drawCompactCandle(draw, view, candles[i], center, slotWidth * static_cast<float>(group));
        }
        draw->PopClipRect();
        return;
    }
    const double priceStep = tpoPriceStep((view.priceMax() - view.priceMin()) /
        std::max(1.0, layout.plot.h / 9.0));
    const auto& exchange = chart.activeInstrument().exchange;
    const int timezoneOffset = exchange.starts_with("NSE") || exchange.starts_with("BSE") ||
        exchange.starts_with("MCX") ? 330 : 0;
    const auto bracketSeconds = tpoBracketSeconds(chart.config().timeframe);
    if (m_store.lock() != store || m_step != priceStep) {
        m_cache.clear();
        m_revision = 0;
        m_store = store;
        m_step = priceStep;
    }
    const auto changes = store->changesSince(m_revision);
    if (changes.all) m_cache.clear();
    else for (const auto minute : changes.minutes) {
        for (auto it = m_cache.begin(); it != m_cache.end();) {
            if (minute >= it->first && minute < it->first + duration) it = m_cache.erase(it);
            else ++it;
        }
    }
    m_revision = changes.revision;
    if (m_cache.size() > 2048) m_cache.clear();
    if (!store->hasRange(series[first].openTime, end)) {
        for (std::size_t i = first; i <= last; ++i)
            drawCompactCandle(draw, view, series[i],
                static_cast<float>(view.xForIndex(static_cast<double>(i) + 0.5)), slotWidth);
        draw->AddText({top.x + 12, top.y + 12}, IM_COL32(210, 190, 155, 255),
                      "TPO history unavailable");
        draw->PopClipRect();
        return;
    }
    for (std::size_t i = first; i <= last; ++i) {
        const auto& candle = series[i];
        const auto finish = i < last ? std::min(series[i + 1].openTime,
            candle.openTime + chart.config().timeframe.nanoseconds()) : end;
        auto found = m_cache.find(candle.openTime);
        if (found == m_cache.end() || found->second.low != candle.low || found->second.high != candle.high) {
            const auto minutes = store->range(candle.openTime, finish);
            auto profile = makeTpoProfile(candle, minutes, priceStep, bracketSeconds, timezoneOffset);
            found = m_cache.insert_or_assign(candle.openTime, Entry{candle.low, candle.high, std::move(profile)}).first;
        }
        const auto& profile = found->second.profile;
        const float center = static_cast<float>(view.xForIndex(static_cast<double>(i) + 0.5));
        if (!profile.maxWidth) {
            drawCompactCandle(draw, view, candle, center, slotWidth);
            continue;
        }
        const float width = slotWidth * 0.86f;
        const float x = center - width * 0.5f;
        const float cellWidth = std::min(12.0f, width / static_cast<float>(profile.maxWidth));
        const float rowHeight = static_cast<float>(std::abs(view.yForPrice(profile.bottom) -
            view.yForPrice(profile.bottom + profile.step)));
        // When letters no longer fit, retain the profile as a small histogram.
        // At very narrow widths, show the value area and POC as a price glyph.
        if (cellWidth < 2.0f || slotWidth < 12.0f) {
            if (slotWidth < 5.0f) {
                const float high = static_cast<float>(view.yForPrice(candle.high));
                const float low = static_cast<float>(view.yForPrice(candle.low));
                const float valueTop = static_cast<float>(view.yForPrice(profile.bottom + (profile.valueHigh + 1) * profile.step));
                const float valueBottom = static_cast<float>(view.yForPrice(profile.bottom + profile.valueLow * profile.step));
                const float poc = static_cast<float>(view.yForPrice(profile.bottom + (profile.poc + 0.5) * profile.step));
                draw->AddLine({center, high}, {center, std::max(low, high + 1.0f)}, IM_COL32(111, 81, 48, 240));
                const float half = std::max(0.5f, width * 0.5f);
                draw->AddRectFilled({center - half, valueTop},
                    {center + half, std::max(valueBottom, valueTop + 1.0f)}, IM_COL32(151, 112, 61, 240));
                draw->AddLine({center - half, poc}, {center + half, poc}, IM_COL32(255, 203, 74, 255));
            } else {
                for (std::size_t r = 0; r < profile.rows.size(); ++r) {
                    if (profile.rows[r].empty()) continue;
                    const float y = static_cast<float>(view.yForPrice(profile.bottom + (r + 1) * profile.step));
                    const float w = std::max(1.0f, width * static_cast<float>(profile.rows[r].size()) /
                        static_cast<float>(profile.maxWidth));
                    const ImU32 color = r == profile.poc ? IM_COL32(240, 193, 76, 255) :
                        (r >= profile.valueLow && r <= profile.valueHigh ? IM_COL32(151, 112, 61, 240) :
                        IM_COL32(91, 68, 43, 225));
                    draw->AddRectFilled({center - w * 0.5f, y},
                        {center + w * 0.5f, y + std::max(1.0f, rowHeight - 0.5f)}, color);
                }
            }
            continue;
        }
        const float fontSize = std::min({ImGui::GetFontSize(), rowHeight * 0.85f, cellWidth * 1.55f});
        for (std::size_t r = 0; r < profile.rows.size(); ++r) {
            const auto& letters = profile.rows[r];
            if (letters.empty()) continue;
            const float y = static_cast<float>(view.yForPrice(profile.bottom + (r + 1) * profile.step));
            const float h = std::max(1.0f, rowHeight - 0.5f);
            const bool poc = r == profile.poc;
            const bool value = r >= profile.valueLow && r <= profile.valueHigh;
            const ImU32 fill = poc ? IM_COL32(220, 177, 68, 235) :
                value ? IM_COL32(91, 68, 43, 210) : IM_COL32(60, 47, 34, 190);
            for (std::size_t col = 0; col < letters.size(); ++col) {
                const float cx = x + static_cast<float>(col) * cellWidth;
                draw->AddRectFilled({cx, y}, {cx + std::max(0.8f, cellWidth - 0.5f), y + h}, fill);
                if (fontSize >= 5.5f && cellWidth >= 3.5f) {
                    const char letter[] = {letters[col], 0};
                    const ImVec2 size = ImGui::GetFont()->CalcTextSizeA(fontSize, FLT_MAX, 0, letter);
                    draw->AddText(ImGui::GetFont(), fontSize,
                        {cx + (cellWidth - size.x) * 0.5f, y + (h - size.y) * 0.5f},
                        poc ? IM_COL32(42, 31, 18, 255) : IM_COL32(231, 210, 175, 255), letter);
                }
            }
            if (poc) {
                draw->AddLine({x, y + h * 0.5f}, {x + width, y + h * 0.5f},
                              IM_COL32(240, 193, 76, 175));
            }
        }
        if (slotWidth >= 25) {
            for (const auto r : {profile.valueLow, profile.valueHigh}) {
                const float y = static_cast<float>(view.yForPrice(profile.bottom +
                    (r + (r == profile.valueHigh ? 1.0 : 0.0)) * profile.step));
                for (float dash = 0; dash < width; dash += 6)
                    draw->AddLine({x + dash, y}, {x + std::min(dash + 3, width), y},
                                  IM_COL32(181, 145, 103, 150));
            }
        }
    }
    draw->PopClipRect();
}

} // namespace vc
