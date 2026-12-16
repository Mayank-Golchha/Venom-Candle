#include "indicators/builtin/overlay/MarketProfileRender.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <imgui.h>

#include "charts/ChartViewport.h"

namespace vc {
namespace {
ImU32 toImU32(Color color, float alphaScale = 1.0f)
{
    return IM_COL32(static_cast<int>(color.r * 255.0f + 0.5f),
                    static_cast<int>(color.g * 255.0f + 0.5f),
                    static_cast<int>(color.b * 255.0f + 0.5f),
                    static_cast<int>(color.a * alphaScale * 255.0f + 0.5f));
}
}

void drawMarketProfile(ImDrawList* dl, const Chart& chart, const ChartLayout& layout,
                       const MarketProfileView& profile, float rangeLeft, float rangeRight,
                       bool fixedRange)
{
    const auto& rows = profile.marketProfileRows();
    if (!dl || rows.empty() || layout.plot.empty()) return;
    const float plotX = static_cast<float>(layout.plot.x);
    const float plotY = static_cast<float>(layout.plot.y);
    const float plotW = static_cast<float>(layout.plot.w);
    const float plotH = static_cast<float>(layout.plot.h);
    const float boundaryWidth = std::max(0.0f, rangeRight - rangeLeft);
    const float width = std::min({static_cast<float>(profile.marketProfileWidth()), plotW,
                                  fixedRange ? boundaryWidth : plotW});
    if (width <= 0.0f) return;

    struct DisplayRow { double low = 0.0, high = 0.0, volume = 0.0; std::vector<unsigned> periods; };
    const float minRowHeight = ImGui::GetFontSize() + 3.0f;
    std::vector<DisplayRow> displayRows;
    displayRows.reserve(rows.size());
    DisplayRow current;
    const auto flush = [&] {
        if (current.periods.empty()) return;
        std::sort(current.periods.begin(), current.periods.end());
        current.periods.erase(std::unique(current.periods.begin(), current.periods.end()), current.periods.end());
        displayRows.push_back(std::move(current));
        current = {};
    };
    for (const MarketProfileRow& row : rows) {
        if (current.periods.empty()) { current.low = row.lowPrice; current.high = row.highPrice; }
        else { current.low = std::min(current.low, row.lowPrice); current.high = std::max(current.high, row.highPrice); }
        current.volume += row.volume;
        current.periods.insert(current.periods.end(), row.periods.begin(), row.periods.end());
        if (std::abs(chart.viewport().yForPrice(current.low) - chart.viewport().yForPrice(current.high)) >= minRowHeight)
            flush();
    }
    flush();
    if (displayRows.empty()) return;

    std::size_t maxCells = 1, maxCount = 1;
    unsigned maxPeriod = 0;
    double maxVolume = 0.0;
    for (const auto& row : displayRows) {
        maxCount = std::max(maxCount, row.periods.size());
        maxCells = std::max(maxCells, row.periods.size());
        maxVolume = std::max(maxVolume, row.volume);
        for (unsigned period : row.periods) maxPeriod = std::max(maxPeriod, period);
    }
    const float cellWidth = std::min(18.0f, width / static_cast<float>(maxCells));
    const bool letters = profile.marketProfileShowLetters() && cellWidth >= 8.0f;
    const float profileWidth = letters ? std::min(width, cellWidth * static_cast<float>(maxCells)) : width;
    const float anchor = fixedRange ? (profile.marketProfileSnapLeft() ? rangeLeft : rangeRight)
        : (profile.marketProfileSnapLeft() ? plotX : plotX + plotW);
    const float panelX = profile.marketProfileSnapLeft() ? anchor : anchor - profileWidth;
    const Color low = profile.marketProfileLowColor(), high = profile.marketProfileHighColor();
    for (const DisplayRow& row : displayRows) {
        float y0 = static_cast<float>(chart.viewport().yForPrice(row.high));
        float y1 = static_cast<float>(chart.viewport().yForPrice(row.low));
        if (y1 < y0) std::swap(y0, y1);
        y1 = std::max(y0 + 1.0f, y1 - 0.5f);
        if (profile.marketProfileShowValueArea() && row.high > profile.marketProfileVal() && row.low < profile.marketProfileVah())
            dl->AddRectFilled({panelX, y0}, {panelX + profileWidth, y1}, toImU32(profile.marketProfileValueAreaColor()));
        if (profile.marketProfileShowVolumeProfile() && maxVolume > 0.0 && row.volume > 0.0) {
            const float volumeWidth = profileWidth * static_cast<float>(row.volume / maxVolume);
            const float x = profile.marketProfileSnapLeft() ? panelX : panelX + profileWidth - volumeWidth;
            dl->AddRectFilled({x, y0}, {x + volumeWidth, y1}, toImU32(high, 0.18f));
        }
        if (letters) {
            for (std::size_t cell = 0; cell < row.periods.size(); ++cell) {
                const unsigned period = row.periods[cell];
                const float x = panelX + static_cast<float>(cell) * cellWidth;
                const ImVec2 tileMin{x + 0.7f, y0 + 0.7f}, tileMax{x + cellWidth - 0.7f, y1 - 0.7f};
                if (tileMax.x <= tileMin.x || tileMax.y <= tileMin.y) continue;
                const float t = maxPeriod == 0 ? 0.0f : static_cast<float>(period) / static_cast<float>(maxPeriod);
                const Color tile{low.r + (high.r - low.r) * t, low.g + (high.g - low.g) * t,
                                 low.b + (high.b - low.b) * t, std::max(low.a, high.a)};
                dl->AddRectFilled(tileMin, tileMax, toImU32(tile));
                if (profile.marketProfileShowSinglePrints() && row.periods.size() == 1)
                    dl->AddRect(tileMin, tileMax, IM_COL32(20, 24, 32, 230), 0.0f, 0, 1.0f);
                const char glyph[2] = {static_cast<char>(period < 26 ? 'A' + period : period < 52 ? 'a' + period - 26 : '0' + (period - 52) % 10), '\0'};
                const float size = std::min({ImGui::GetFontSize(), tileMax.x - tileMin.x - 1.0f, tileMax.y - tileMin.y - 1.0f});
                if (size >= 5.0f) {
                    const ImVec2 textSize = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, glyph);
                    dl->AddText(ImGui::GetFont(), size, {x + (cellWidth - textSize.x) * 0.5f, y0 + (y1 - y0 - textSize.y) * 0.5f}, IM_COL32(18, 22, 29, 245), glyph);
                }
            }
        } else {
            const float amount = static_cast<float>(row.periods.size()) / static_cast<float>(maxCount);
            const Color fill{low.r + (high.r - low.r) * amount, low.g + (high.g - low.g) * amount,
                             low.b + (high.b - low.b) * amount, low.a + (high.a - low.a) * amount};
            const float barWidth = profileWidth * amount;
            const float x = profile.marketProfileSnapLeft() ? panelX : panelX + profileWidth - barWidth;
            dl->AddRectFilled({x, y0}, {x + barWidth, y1}, toImU32(fill));
        }
    }
    const auto horizontal = [&](double price, Color color, float thickness, float x0, float x1) {
        if (!std::isfinite(price) || price <= 0.0) return;
        const float y = static_cast<float>(chart.viewport().yForPrice(price));
        if (y >= plotY && y <= plotY + plotH) dl->AddLine({x0, y}, {x1, y}, toImU32(color), thickness);
    };
    if (profile.marketProfileShowPoc()) horizontal(profile.marketProfilePoc(), profile.marketProfilePocColor(), 2.0f, panelX, panelX + profileWidth);
    if (profile.marketProfileShowValueArea()) {
        horizontal(profile.marketProfileVah(), profile.marketProfilePocColor(), 1.0f, panelX, panelX + profileWidth);
        horizontal(profile.marketProfileVal(), profile.marketProfilePocColor(), 1.0f, panelX, panelX + profileWidth);
    }
    const float markerLeft = fixedRange ? rangeLeft : plotX;
    const float markerRight = fixedRange ? rangeRight : plotX + plotW;
    if (profile.marketProfileShowInitialBalance()) {
        horizontal(profile.marketProfileIbHigh(), profile.marketProfileMarkerColor(), 1.0f, markerLeft, markerRight);
        horizontal(profile.marketProfileIbLow(), profile.marketProfileMarkerColor(), 1.0f, markerLeft, markerRight);
    }
    if (profile.marketProfileShowOpenMidCurrent()) {
        horizontal(profile.marketProfileOpen(), profile.marketProfileMarkerColor(), 1.0f, markerLeft, markerRight);
        horizontal(profile.marketProfileMid(), profile.marketProfileMarkerColor(), 1.0f, markerLeft, markerRight);
        horizontal(profile.marketProfileLast(), profile.marketProfileHighColor(), 1.0f, markerLeft, markerRight);
    }
}
} // namespace vc
