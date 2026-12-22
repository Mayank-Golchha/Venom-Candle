#include "renderers/IndicatorOverlayRenderer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

#include <imgui.h>

#include "charts/Chart.h"
#include "charts/AxisTicks.h"
#include "charts/ChartViewport.h"
#include "indicators/api/IndicatorPane.h"
#include "indicators/api/IndicatorTypes.h"
#include "indicators/api/OverlayIndicator.h"
#include "indicators/api/PaneIndicator.h"
#include "indicators/builtin/overlay/DeltaProfile.h"
#include "indicators/builtin/overlay/StackedImbalance.h"
#include "indicators/builtin/overlay/InstitutionalLevels.h"
#include "indicators/builtin/overlay/MarketProfile.h"
#include "indicators/builtin/overlay/LiquidityHeatmap.h"
#include "indicators/builtin/overlay/GexHeatmap.h"
#include "indicators/builtin/overlay/OiWalls.h"
#include "indicators/builtin/overlay/OiProfile.h"
#include "indicators/custom/orderflow/BigTrades.h"
#include "indicators/ml/LorentzianClassification.h"
#include "indicators/ml/Venom930Breakout.h"
#include "utils/Format.h"
#include "utils/Log.h"
#include "utils/Rect.h"

namespace vc {
namespace {

ImU32 toImU32(const Color& color, float alphaScale = 1.0f)
{
    const float a = color.a * alphaScale;
    return IM_COL32(static_cast<int>(color.r * 255.0f + 0.5f),
                    static_cast<int>(color.g * 255.0f + 0.5f),
                    static_cast<int>(color.b * 255.0f + 0.5f),
                    static_cast<int>(a * 255.0f + 0.5f));
}

TimestampNs istTimestamp(int ymd, int minute)
{
    using namespace std::chrono;
    const year_month_day date{year{ymd / 10000}, month{static_cast<unsigned>((ymd / 100) % 100)},
                              day{static_cast<unsigned>(ymd % 100)}};
    if (!date.ok()) return 0;
    const auto utc = sys_days{date} + minutes{minute - 330};
    return duration_cast<nanoseconds>(utc.time_since_epoch()).count();
}

void drawDashedHorizontal(ImDrawList* drawList, float x0, float x1, float y,
                          ImU32 color, float dashLength, float gapLength, float thickness)
{
    const float period = dashLength + gapLength;
    if (period <= 0.0f || x1 <= x0) return;
    for (float x = x0; x < x1; x += period)
        drawList->AddLine({x, y}, {std::min(x + dashLength, x1), y}, color, thickness);
}

void drawLevelLabel(ImDrawList* drawList, ImFont* font, float fontSize, float x, float y,
                    const char* text, ImU32 color)
{
    const ImVec2 size = font->CalcTextSizeA(fontSize, std::numeric_limits<float>::max(), 0.0f, text);
    const ImVec2 textMin{x + 6.0f, y - size.y - 4.0f};
    const ImVec2 textMax{textMin.x + size.x, textMin.y + size.y};
    drawList->AddRectFilled({textMin.x - 2.0f, textMin.y - 1.0f},
                            {textMax.x + 2.0f, textMax.y + 1.0f},
                            IM_COL32(10, 12, 16, 210), 2.0f);
    drawList->AddText(font, fontSize, textMin, color, text);
}

} // namespace

// ---------------------------------------------------------------------------
// Coordinate helpers
// ---------------------------------------------------------------------------

float IndicatorOverlayRenderer::xForIndex(double idx, double leftIndex,
                                           double pixelsPerCandle,
                                           float plotX) noexcept
{
    return plotX + static_cast<float>((idx - leftIndex + 0.5) * pixelsPerCandle);
}

float IndicatorOverlayRenderer::yForValue(double value, double vmin, double vmax,
                                           float plotY, float plotH) noexcept
{
    if (vmax <= vmin) return plotY + plotH * 0.5f;
    const double t = (value - vmin) / (vmax - vmin);
    return plotY + plotH - static_cast<float>(t * static_cast<double>(plotH));
}

// ---------------------------------------------------------------------------
// Line drawing (decimated — skip if same pixel column)
// ---------------------------------------------------------------------------

void IndicatorOverlayRenderer::drawLines(ImDrawList* dl,
    const IndicatorLine* lines, std::size_t lineCount,
    double leftIndex, double pixelsPerCandle,
    float plotX, float plotY, float plotH,
    double vmin, double vmax) const
{
    for (std::size_t li = 0; li < lineCount; ++li) {
        const IndicatorLine& line = lines[li];
        if (!line.points.empty() == false) continue;

        const ImU32 col = IM_COL32(
            static_cast<int>(line.color.r * 255.0f),
            static_cast<int>(line.color.g * 255.0f),
            static_cast<int>(line.color.b * 255.0f),
            static_cast<int>(line.color.a * 255.0f));

        std::vector<ImVec2> pts;
        pts.reserve(line.points.size());
        float prevX = -1e9f;
        for (const auto& pt : line.points) {
            const float x = xForIndex(static_cast<double>(pt.index),
                                      leftIndex, pixelsPerCandle, plotX);
            if (x < plotX - 2.0f) continue;
            const float y = yForValue(pt.value, vmin, vmax, plotY, plotH);
            if (line.stepped && !pts.empty() && std::abs(x - prevX) >= 0.5f) {
                pts.push_back({x, pts.back().y});
                pts.push_back({x, y});
                prevX = x;
                continue;
            }
            // Decimate: skip if within 0.5 px of the previous point.
            if (std::abs(x - prevX) < 0.5f && !pts.empty()) {
                pts.back().y = y;
                continue;
            }
            prevX = x;
            pts.push_back({x, y});
        }
        if (pts.size() >= 2) {
            dl->AddPolyline(pts.data(), static_cast<int>(pts.size()),
                            col, ImDrawFlags_None, line.lineWidth);
        }
    }
}

// ---------------------------------------------------------------------------
// Band drawing (filled polygon between upper and lower)
// ---------------------------------------------------------------------------

void IndicatorOverlayRenderer::drawBands(ImDrawList* dl,
    const IndicatorBand* bands, std::size_t bandCount,
    double leftIndex, double pixelsPerCandle,
    float plotX, float plotY, float plotW, float plotH,
    double vmin, double vmax) const
{
    for (std::size_t bi = 0; bi < bandCount; ++bi) {
        const IndicatorBand& band = bands[bi];
        const std::size_t n = std::min(band.upper.size(), band.lower.size());
        if (n < 2) continue;

        // The combined upper + reversed lower outline is generally concave,
        // so AddConvexPolyFilled triangulates it incorrectly and leaves long
        // horizontal wedges. Build the band as one indexed strip of convex
        // quads instead. Decimate to one sample per pixel column first.
        const double leftVisible = leftIndex - 1.0;
        const double rightVisible = leftIndex + static_cast<double>(plotW) / pixelsPerCandle + 1.0;
        auto beginIt = std::lower_bound(band.upper.begin(), band.upper.begin() + static_cast<std::ptrdiff_t>(n), leftVisible,
            [](const IndicatorPoint& point, double index) { return static_cast<double>(point.index) < index; });
        std::size_t begin = static_cast<std::size_t>(beginIt - band.upper.begin());
        if (begin > 0) --begin;
        auto endIt = std::upper_bound(band.upper.begin() + static_cast<std::ptrdiff_t>(begin),
            band.upper.begin() + static_cast<std::ptrdiff_t>(n), rightVisible,
            [](double index, const IndicatorPoint& point) { return index < static_cast<double>(point.index); });
        const std::size_t end = static_cast<std::size_t>(endIt - band.upper.begin());
        if (end <= begin + 1) continue;

        std::vector<ImVec2> upperPoints;
        std::vector<ImVec2> lowerPoints;
        const std::size_t capacity = std::min<std::size_t>(end - begin, static_cast<std::size_t>(plotW) + 4u);
        upperPoints.reserve(capacity);
        lowerPoints.reserve(capacity);
        float previousX = -std::numeric_limits<float>::infinity();
        for (std::size_t i = begin; i < end; ++i) {
            const float x = xForIndex(static_cast<double>(band.upper[i].index), leftIndex, pixelsPerCandle, plotX);
            const ImVec2 up{x, yForValue(band.upper[i].value, vmin, vmax, plotY, plotH)};
            const ImVec2 low{x, yForValue(band.lower[i].value, vmin, vmax, plotY, plotH)};
            if (!upperPoints.empty() && x - previousX < 0.75f) {
                upperPoints.back() = up;
                lowerPoints.back() = low;
            } else {
                upperPoints.push_back(up);
                lowerPoints.push_back(low);
                previousX = x;
            }
        }
        const std::size_t points = upperPoints.size();
        if (points < 2 || points > 32760) continue;

        const ImU32 fillCol = IM_COL32(
            static_cast<int>(band.fillColor.r * 255.0f),
            static_cast<int>(band.fillColor.g * 255.0f),
            static_cast<int>(band.fillColor.b * 255.0f),
            static_cast<int>(band.fillColor.a * 255.0f));
        const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
        dl->PrimReserve(static_cast<int>((points - 1) * 6), static_cast<int>(points * 2));
        const unsigned int base = dl->_VtxCurrentIdx;
        for (std::size_t i = 0; i < points; ++i) {
            dl->PrimWriteVtx(upperPoints[i], uv, fillCol);
            dl->PrimWriteVtx(lowerPoints[i], uv, fillCol);
        }
        for (std::size_t i = 0; i + 1 < points; ++i) {
            const auto u0 = static_cast<ImDrawIdx>(base + static_cast<unsigned int>(i * 2));
            const auto l0 = static_cast<ImDrawIdx>(u0 + 1);
            const auto u1 = static_cast<ImDrawIdx>(u0 + 2);
            const auto l1 = static_cast<ImDrawIdx>(u0 + 3);
            dl->PrimWriteIdx(u0); dl->PrimWriteIdx(l0); dl->PrimWriteIdx(u1);
            dl->PrimWriteIdx(u1); dl->PrimWriteIdx(l0); dl->PrimWriteIdx(l1);
        }

        // Upper line.
        {
            const ImU32 col = IM_COL32(
                static_cast<int>(band.upperColor.r * 255.0f),
                static_cast<int>(band.upperColor.g * 255.0f),
                static_cast<int>(band.upperColor.b * 255.0f),
                static_cast<int>(band.upperColor.a * 255.0f));
            if (upperPoints.size() >= 2) {
                dl->AddPolyline(upperPoints.data(), static_cast<int>(upperPoints.size()),
                                col, ImDrawFlags_None, band.lineWidth);
            }
        }
        // Lower line.
        {
            const ImU32 col = IM_COL32(
                static_cast<int>(band.lowerColor.r * 255.0f),
                static_cast<int>(band.lowerColor.g * 255.0f),
                static_cast<int>(band.lowerColor.b * 255.0f),
                static_cast<int>(band.lowerColor.a * 255.0f));
            if (lowerPoints.size() >= 2) {
                dl->AddPolyline(lowerPoints.data(), static_cast<int>(lowerPoints.size()),
                                col, ImDrawFlags_None, band.lineWidth);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Bar / histogram drawing
// ---------------------------------------------------------------------------

void IndicatorOverlayRenderer::drawBars(ImDrawList* dl,
    const IndicatorBar* bars, std::size_t barCount,
    double leftIndex, double pixelsPerCandle,
    float plotX, float plotY, float plotH,
    double vmin, double vmax) const
{
    const float barW = std::max(1.0f, static_cast<float>(pixelsPerCandle) * 0.7f);
    const float zero = yForValue(0.0, vmin, vmax, plotY, plotH);

    for (std::size_t i = 0; i < barCount; ++i) {
        const IndicatorBar& bar = bars[i];
        const float x = xForIndex(static_cast<double>(bar.index),
                                  leftIndex, pixelsPerCandle, plotX);
        if (x < plotX - barW || x > plotX + 1e6f) continue;

        const float yTop = yForValue(bar.value, vmin, vmax, plotY, plotH);
        const ImU32 col  = IM_COL32(
            static_cast<int>(bar.color.r * 255.0f),
            static_cast<int>(bar.color.g * 255.0f),
            static_cast<int>(bar.color.b * 255.0f),
            static_cast<int>(bar.color.a * 255.0f));

        const float left  = x - barW * 0.5f;
        const float right = x + barW * 0.5f;
        if (bar.value >= 0.0) {
            dl->AddRectFilled({left, yTop}, {right, zero}, col);
        } else {
            dl->AddRectFilled({left, zero}, {right, yTop}, col);
        }
    }
}

void IndicatorOverlayRenderer::drawCandles(ImDrawList* dl, const IndicatorCandle* candles, std::size_t count,
    double leftIndex, double pixelsPerCandle, float plotX, float plotY, float plotH,
    double vmin, double vmax) const
{
    const float bodyW = std::max(1.0f, static_cast<float>(pixelsPerCandle) * 0.62f);
    for (std::size_t i=0; i<count; ++i) {
        const auto& c = candles[i];
        const float x = xForIndex(static_cast<double>(c.index), leftIndex, pixelsPerCandle, plotX);
        if (x < plotX-bodyW || x > plotX+1e6f) continue;
        const float yo=yForValue(c.open,vmin,vmax,plotY,plotH), yc=yForValue(c.close,vmin,vmax,plotY,plotH);
        const float yh=yForValue(c.high,vmin,vmax,plotY,plotH), yl=yForValue(c.low,vmin,vmax,plotY,plotH);
        const ImU32 color=IM_COL32(int(c.color.r*255),int(c.color.g*255),int(c.color.b*255),int(c.color.a*255));
        dl->AddLine({x,yh},{x,yl},color,1.0f);
        dl->AddRectFilled({x-bodyW*.5f,std::min(yo,yc)},{x+bodyW*.5f,std::max(yo,yc)+0.8f},color);
    }
}

// ---------------------------------------------------------------------------
// Public interface
// ---------------------------------------------------------------------------

void IndicatorOverlayRenderer::drawOverlays(ImDrawList* dl,
                                             const Chart& chart,
                                             const ChartLayout& layout) const
{
    if (chart.overlays().empty()) return;

    const ChartViewport& vp  = chart.viewport();
    const Rect&          plt = layout.plot;
    if (plt.empty()) return;

    const double leftIndex       = vp.leftIndex();
    const double pixelsPerCandle = vp.pixelsPerCandle();
    const float  plotX = static_cast<float>(plt.x);
    const float  plotY = static_cast<float>(plt.y);
    const float  plotH = static_cast<float>(plt.h);

    // Value range from viewport (chart auto-scale).
    double vmin = vp.priceMin();
    double vmax = vp.priceMax();
    if (vmax <= vmin) { vmin = 0.0; vmax = 1.0; }

    // Clip to plot rectangle.
    dl->PushClipRect({plotX, plotY},
                     {plotX + static_cast<float>(plt.w),
                      plotY + plotH}, true);

    for (const auto& overlay : chart.overlays()) {
        if (!overlay->visible) continue;
        if (const auto* breakout = dynamic_cast<const Venom930BreakoutView*>(overlay.get())) {
            const auto& levels = breakout->venom930Levels();
            const auto& candles = chart.series().candles();
            if (!levels.empty() && !candles.empty() &&
                (chart.series().timeframe().secondsCount() == 60 || chart.series().timeframe().secondsCount() == 300)) {
                const double indexStep = 60.0 / static_cast<double>(chart.series().timeframe().secondsCount());
                ImFont* font = ImGui::GetFont();
                const float labelSize = std::max(11.0f, ImGui::GetFontSize() * 0.9f);
                const auto drawRay = [&](double startIndex, double endIndex, double price,
                                         const Color& color, const char* label, bool dashed) {
                    if (!std::isfinite(price) || price <= 0.0) return;
                    const float x0 = static_cast<float>(vp.xForIndex(startIndex + 0.5));
                    // Index edges are shared by adjacent candles. Ending on
                    // the session boundary keeps compressed overnight gaps
                    // from extending the ray into the next day's first bar.
                    const float x1 = static_cast<float>(vp.xForIndex(endIndex));
                    const float y = static_cast<float>(vp.yForPrice(price));
                    const ImU32 drawColor = toImU32(color);
                    if (dashed) drawDashedHorizontal(dl, x0, x1, y, drawColor, 5.0f, 4.0f, 1.0f);
                    else dl->AddLine({x0, y}, {x1, y}, drawColor, 1.5f);
                    drawLevelLabel(dl, font, labelSize, x0, y, label, drawColor);
                };

                for (const auto& day : levels) {
                    const TimestampNs openRangeTime = istTimestamp(day.ymd, 9 * 60 + 15);
                    if (openRangeTime == 0) continue;
                    const auto candle = std::lower_bound(candles.begin(), candles.end(), openRangeTime,
                        [](const Candle& item, TimestampNs time) { return item.openTime < time; });
                    if (candle == candles.end() || candle->openTime != openRangeTime) continue;
                    const double rangeStartIndex = static_cast<double>(candle - candles.begin());
                    const double projectionStartIndex = rangeStartIndex + 15.0 * indexStep;
                    const double sessionEndIndex = rangeStartIndex + 375.0 * indexStep;

                    if (breakout->showOpeningRange()) {
                        if (std::isfinite(day.orh) && day.orh > 0.0)
                            drawRay(rangeStartIndex, sessionEndIndex, day.orh,
                                breakout->openingRangeColor(), "ORH", true);
                        if (std::isfinite(day.orl) && day.orl > 0.0)
                            drawRay(rangeStartIndex, sessionEndIndex, day.orl,
                                breakout->openingRangeColor(), "ORL", true);
                        if (breakout->showMidpoint() && std::isfinite(day.mid) && day.mid > 0.0) {
                            const float x0 = static_cast<float>(vp.xForIndex(rangeStartIndex + 0.5));
                            const float x1 = static_cast<float>(vp.xForIndex(sessionEndIndex));
                            const float y = static_cast<float>(vp.yForPrice(day.mid));
                            const ImU32 color = toImU32(breakout->openingRangeColor(), 0.72f);
                            drawDashedHorizontal(dl, x0, x1, y, color, 1.0f, 3.0f, 1.0f);
                            drawLevelLabel(dl, font, labelSize, x0, y, "MID", color);
                        }
                    }

                    if (breakout->showProjections()) {
                        for (const auto& projection : day.projections) {
                            if (!std::isfinite(projection.price) || projection.price <= 0.0 ||
                                !std::isfinite(projection.probability)) continue;
                            char label[64];
                            std::snprintf(label, sizeof(label), "%s %.0f%%  %.2f",
                                projection.withMove ? "WITH" : "AGAINST",
                                projection.probability * 100.0, projection.price);
                            drawRay(projectionStartIndex, sessionEndIndex, projection.price,
                                projection.withMove ? breakout->withMoveColor() : breakout->againstMoveColor(),
                                label, false);
                        }
                    }

                    if (breakout->showProtection()) {
                        drawRay(projectionStartIndex, sessionEndIndex, day.stopUpBreak,
                            breakout->protectionColor(), "UP BREAK STOP", true);
                        drawRay(projectionStartIndex, sessionEndIndex, day.stopDownBreak,
                            breakout->protectionColor(), "DOWN BREAK STOP", true);
                    }
                }
            }
        }
        if (const auto* lorentzian = dynamic_cast<const LorentzianClassificationView*>(overlay.get())) {
            const auto& results = lorentzian->lorentzianResults();
            const auto& candles = chart.series().candles();
            if (!results.empty() && !candles.empty()) {
                const auto firstVisible = std::min(candles.size() - 1,
                    static_cast<std::size_t>(std::max(0.0, std::floor(leftIndex) - 1.0)));
                const auto endVisible = std::min(candles.size(), static_cast<std::size_t>(std::max(0.0,
                    std::ceil(leftIndex + vp.visibleCandles()) + 1.0)));
                auto result = std::lower_bound(results.begin(), results.end(), candles[firstVisible].openTime,
                    [](const LorentzianBarResult& item, TimestampNs time) { return item.time < time; });
                ImFont* font = ImGui::GetFont();
                const float scoreFontSize = std::max(9.0f, ImGui::GetFontSize() * 0.78f);
                for (std::size_t index = firstVisible; index < endVisible && result != results.end(); ++index) {
                    const auto& candle = candles[index];
                    while (result != results.end() && result->time < candle.openTime) ++result;
                    if (result == results.end()) break;
                    if (result->time != candle.openTime) continue;

                    const float x = static_cast<float>(vp.xForIndex(static_cast<double>(index) + 0.5));
                    const double range = std::max(candle.high - candle.low, candle.close * 0.002);
                    const float yHigh = static_cast<float>(vp.yForPrice(candle.high));
                    const float yLow = static_cast<float>(vp.yForPrice(candle.low));
                    if (result->prediction != 0.0) {
                        char score[16];
                        std::snprintf(score, sizeof(score), "%.0f", result->prediction);
                        const bool positive = result->prediction > 0.0;
                        const Color& sourceColor = positive
                            ? lorentzian->lorentzianRisingColor() : lorentzian->lorentzianFallingColor();
                        const ImU32 scoreColor = toImU32(sourceColor, 0.92f);
                        const ImVec2 size = font->CalcTextSizeA(scoreFontSize,
                            std::numeric_limits<float>::max(), 0.0f, score);
                        const float y = positive
                            ? yHigh - static_cast<float>(range * 0.10) - size.y
                            : yLow + static_cast<float>(range * 0.10);
                        dl->AddText(font, scoreFontSize,
                            {x - size.x * 0.5f + 1.0f, y + 1.0f}, IM_COL32(8, 10, 14, 190), score);
                        dl->AddText(font, scoreFontSize,
                            {x - size.x * 0.5f, y}, scoreColor, score);
                    }

                    const float arrowX = x;
                    constexpr float halfWidth = 4.0f;
                    constexpr float headHeight = 5.0f;
                    constexpr float stemEnd = 8.0f;
                    if (result->startLong) {
                        const float tipY = yLow + 12.0f;
                        const ImU32 color = toImU32(lorentzian->lorentzianRisingColor());
                        dl->AddTriangleFilled({arrowX, tipY - headHeight},
                            {arrowX - halfWidth, tipY + 1.0f}, {arrowX + halfWidth, tipY + 1.0f}, color);
                        dl->AddLine({arrowX, tipY}, {arrowX, tipY + stemEnd - 2.0f}, color, 1.6f);
                    } else if (result->startShort) {
                        const float tipY = yHigh - 12.0f;
                        const ImU32 color = toImU32(lorentzian->lorentzianFallingColor());
                        dl->AddTriangleFilled({arrowX - halfWidth, tipY - 1.0f},
                            {arrowX + halfWidth, tipY - 1.0f}, {arrowX, tipY + headHeight}, color);
                        dl->AddLine({arrowX, tipY - stemEnd + 2.0f}, {arrowX, tipY}, color, 1.6f);
                    }
                }
            }
        }
        if (const auto* gex = dynamic_cast<const GexHeatmapView*>(overlay.get())) {
            const float extension = std::clamp(gex->horizontalExtension(), 10.0f, 100.0f) * 0.01f;
            const float x0 = plotX + static_cast<float>(plt.w) * (1.0f - extension);
            const float x1 = plotX + static_cast<float>(plt.w);
            const float thickness = std::clamp(gex->bandThickness(), 2.0f, 40.0f);
            double maxMagnitude = 0.0;
            for (const auto& level : gex->gexLevels()) maxMagnitude = std::max(maxMagnitude, std::abs(level.value));
            if (maxMagnitude > 0.0) for (const auto& level : gex->gexLevels()) {
                const float y = static_cast<float>(vp.yForPrice(level.price));
                if (y < plotY - thickness || y > plotY + plotH + thickness) continue;
                const Color& base = level.value >= 0.0 ? gex->positiveColor() : gex->negativeColor();
                const float relative = static_cast<float>(std::sqrt(std::abs(level.value) / maxMagnitude));
                const float intensity = std::clamp(gex->bandIntensity() * (0.45f + 0.55f * relative), 0.1f, 3.0f);
                const float alpha = std::clamp(gex->bandOpacity() * intensity, 0.01f, 0.92f);
                const auto tint = [&base](float a) { return toImU32(Color{base.r, base.g, base.b, a}); };
                dl->AddRectFilled({x0, y - thickness * 1.15f}, {x1, y + thickness * 1.15f}, tint(alpha * 0.10f));
                dl->AddRectFilled({x0, y - thickness * 0.72f}, {x1, y + thickness * 0.72f}, tint(alpha * 0.25f));
                dl->AddRectFilled({x0, y - thickness * 0.34f}, {x1, y + thickness * 0.34f}, tint(alpha));
            }
        }
        if (const auto* walls = dynamic_cast<const OiWallsView*>(overlay.get())) {
            const auto drawWall = [&](double price, double oi, ImU32 color, const char* label) {
                if (!(price > 0.0) || !(oi > 0.0)) return;
                const float y = static_cast<float>(vp.yForPrice(price));
                if (y < plotY || y > plotY + plotH) return;
                drawDashedHorizontal(dl, plotX, plotX + static_cast<float>(plt.w), y, color, 8.0f, 5.0f, 1.5f);
                char text[96]; std::snprintf(text, sizeof(text), "%s %.2f  OI %.0f", label, price, oi);
                drawLevelLabel(dl, ImGui::GetFont(), ImGui::GetFontSize(), plotX + 8.0f, y, text, color);
            };
            drawWall(walls->callWallPrice(), walls->callWallOi(), IM_COL32(80, 210, 150, 235), "CALL WALL");
            drawWall(walls->putWallPrice(), walls->putWallOi(), IM_COL32(235, 105, 105, 235), "PUT WALL");
        }
        if (const auto* profile = dynamic_cast<const OiProfileView*>(overlay.get())) {
            double maxOi=0.0;
            for(const auto& level:profile->oiProfileLevels()) maxOi=std::max({maxOi,level.callOi,level.putOi});
            if(maxOi>0.0) {
                constexpr float maxWidth=120.0f, rowHeight=5.0f;
                for(const auto& level:profile->oiProfileLevels()) {
                    const float y=static_cast<float>(vp.yForPrice(level.strike));
                    if(y<plotY-4.0f || y>plotY+plotH+4.0f) continue;
                    const float callW=maxWidth*static_cast<float>(level.callOi/maxOi);
                    const float putW=maxWidth*static_cast<float>(level.putOi/maxOi);
                    if(callW>0.5f) dl->AddRectFilled({plotX+static_cast<float>(plt.w)-callW,y-rowHeight},{plotX+static_cast<float>(plt.w),y-0.5f},IM_COL32(65,195,135,180));
                    if(putW>0.5f) dl->AddRectFilled({plotX+static_cast<float>(plt.w)-putW,y+0.5f},{plotX+static_cast<float>(plt.w),y+rowHeight},IM_COL32(225,90,95,180));
                }
            }
        }
        if (const auto* trades = dynamic_cast<const BigTradesView*>(overlay.get())) {
            const auto& series = chart.series();
            for (const BigTradeEvent& event : trades->bigTradeEvents()) {
                if (!(event.price > 0.0) || !std::isfinite(event.price)
                    || event.candleIndex >= series.size()) continue;
                const ImVec2 center{
                    static_cast<float>(vp.xForIndex(static_cast<double>(event.candleIndex) + 0.5)),
                    static_cast<float>(vp.yForPrice(event.price))};
                const float candleWidth = static_cast<float>(vp.pixelsPerCandle());
                const float maxRadius = std::max(2.0f, candleWidth * 0.30f);
                const float minRadius = std::min(maxRadius, std::max(2.0f, candleWidth * 0.04f));
                const float radius = std::clamp(event.radius * candleWidth * 0.01f,
                                                minRadius, maxRadius);
                const Color& sourceColor = event.side == BigTradeSide::Buy
                    ? trades->bigTradeBuyColor() : trades->bigTradeSellColor();
                const float opacity = 0.45f + 0.55f * static_cast<float>(event.strength);
                const ImU32 fill = toImU32(sourceColor, opacity);
                const ImU32 edge = IM_COL32(12, 14, 18, 220);
                if (trades->bigTradeDiamondShape()) {
                    dl->AddQuadFilled({center.x, center.y - radius},
                                      {center.x + radius, center.y},
                                      {center.x, center.y + radius},
                                      {center.x - radius, center.y}, fill);
                    dl->AddQuad({center.x, center.y - radius},
                                {center.x + radius, center.y},
                                {center.x, center.y + radius},
                                {center.x - radius, center.y}, edge, 1.0f);
                } else {
                    dl->AddCircleFilled(center, radius, fill, 20);
                    dl->AddCircle(center, radius, edge, 20, 1.0f);
                }
                if (trades->bigTradeShowLabels() && !event.label.empty()) {
                    const ImVec2 textSize = ImGui::CalcTextSize(event.label.c_str());
                    const ImVec2 position{center.x - textSize.x * 0.5f,
                        radius >= 13.0f ? center.y - textSize.y * 0.5f
                                        : center.y - radius - textSize.y - 2.0f};
                    dl->AddText({position.x + 1.0f, position.y + 1.0f}, IM_COL32(0, 0, 0, 220), event.label.c_str());
                    dl->AddText(position, IM_COL32(255, 255, 255, 245), event.label.c_str());
                }
            }
        }
        if (const auto* profile = dynamic_cast<const MarketProfileView*>(overlay.get())) {
            const auto& rows = profile->marketProfileRows();
            if (!rows.empty()) {
                struct DisplayRow {
                    double low = 0.0;
                    double high = 0.0;
                    double volume = 0.0;
                    std::vector<unsigned> periods;
                };
                // Leave room for the tile insets and a full glyph after rows
                // are merged at zoomed-out scales.
                const float minRowHeight = ImGui::GetFontSize() + 3.0f;
                std::vector<DisplayRow> displayRows;
                displayRows.reserve(rows.size());
                DisplayRow current;
                const auto flushRow = [&] {
                    if (current.periods.empty()) return;
                    std::sort(current.periods.begin(), current.periods.end());
                    current.periods.erase(std::unique(current.periods.begin(), current.periods.end()),
                                          current.periods.end());
                    displayRows.push_back(std::move(current));
                    current = {};
                };
                for (const MarketProfileRow& row : rows) {
                    if (current.periods.empty()) {
                        current.low = row.lowPrice;
                        current.high = row.highPrice;
                    } else {
                        current.low = std::min(current.low, row.lowPrice);
                        current.high = std::max(current.high, row.highPrice);
                    }
                    current.volume += row.volume;
                    current.periods.insert(current.periods.end(), row.periods.begin(), row.periods.end());
                    const float yLow = static_cast<float>(vp.yForPrice(current.low));
                    const float yHigh = static_cast<float>(vp.yForPrice(current.high));
                    if (std::abs(yLow - yHigh) >= minRowHeight) flushRow();
                }
                flushRow();

                std::size_t maxRowCells = 1;
                std::size_t maxCount = 1;
                unsigned maxPeriod = 0;
                double maxVolume = 0.0;
                for (const auto& row : displayRows) {
                    maxCount = std::max(maxCount, row.periods.size());
                    maxVolume = std::max(maxVolume, row.volume);
                    for (const unsigned period : row.periods)
                        maxPeriod = std::max(maxPeriod, period);
                    maxRowCells = std::max(maxRowCells, row.periods.size());
                }
                const float width = std::min(static_cast<float>(profile->marketProfileWidth()),
                                             static_cast<float>(plt.w));
                const float cellWidth = std::min(18.0f, width / static_cast<float>(maxRowCells));
                const bool drawLetters = profile->marketProfileShowLetters() && cellWidth >= 8.0f;
                const float profileWidth = drawLetters
                    ? std::min(width, cellWidth * static_cast<float>(maxRowCells)) : width;
                const float anchor = profile->marketProfileSnapLeft()
                    ? plotX : plotX + static_cast<float>(plt.w);
                const float panelX = profile->marketProfileSnapLeft() ? anchor : anchor - profileWidth;
                const Color low = profile->marketProfileLowColor();
                const Color high = profile->marketProfileHighColor();
                for (const DisplayRow& row : displayRows) {
                    float y0 = static_cast<float>(vp.yForPrice(row.high));
                    float y1 = static_cast<float>(vp.yForPrice(row.low));
                    if (y1 < y0) std::swap(y0, y1);
                    y1 = std::max(y0 + 1.0f, y1 - 0.5f);
                    if (profile->marketProfileShowValueArea() &&
                        row.high > profile->marketProfileVal() &&
                        row.low < profile->marketProfileVah())
                        dl->AddRectFilled({panelX, y0}, {panelX + profileWidth, y1},
                                          toImU32(profile->marketProfileValueAreaColor()));

                    if (profile->marketProfileShowVolumeProfile() && maxVolume > 0.0 && row.volume > 0.0) {
                        const float volumeWidth = profileWidth * static_cast<float>(row.volume / maxVolume);
                        const float x0 = profile->marketProfileSnapLeft()
                            ? panelX : panelX + profileWidth - volumeWidth;
                        dl->AddRectFilled({x0, y0}, {x0 + volumeWidth, y1}, toImU32(high, 0.18f));
                    }
                    if (drawLetters) {
                        for (std::size_t cell = 0; cell < row.periods.size(); ++cell) {
                            const unsigned period = row.periods[cell];
                            const float x = panelX + static_cast<float>(cell) * cellWidth;
                            const float inset = 0.7f;
                            const float intensity = maxPeriod == 0 ? 0.0f
                                : static_cast<float>(period) / static_cast<float>(maxPeriod);
                            const Color tile{
                                low.r + (high.r - low.r) * intensity,
                                low.g + (high.g - low.g) * intensity,
                                low.b + (high.b - low.b) * intensity,
                                std::max(low.a, high.a)};
                            const ImVec2 tileMin{x + inset, y0 + inset};
                            const ImVec2 tileMax{x + cellWidth - inset, y1 - inset};
                            if (tileMax.x <= tileMin.x || tileMax.y <= tileMin.y) continue;
                            dl->AddRectFilled(tileMin, tileMax, toImU32(tile));
                            if (profile->marketProfileShowSinglePrints() && row.periods.size() == 1)
                                dl->AddRect(tileMin, tileMax, IM_COL32(20, 24, 32, 230), 0.0f, 0, 1.0f);
                            const char glyph[2] = {static_cast<char>(
                                period < 26 ? 'A' + period : period < 52 ? 'a' + (period - 26)
                                : '0' + ((period - 52) % 10)), '\0'};
                            const float textSize = std::min({ImGui::GetFontSize(),
                                tileMax.x - tileMin.x - 1.0f, tileMax.y - tileMin.y - 1.0f});
                            if (textSize >= 5.0f) {
                                const ImVec2 size = ImGui::GetFont()->CalcTextSizeA(
                                    textSize, std::numeric_limits<float>::max(), 0.0f, glyph);
                                dl->AddText(ImGui::GetFont(), textSize,
                                    {x + (cellWidth - size.x) * 0.5f,
                                     y0 + (y1 - y0 - size.y) * 0.5f},
                                    IM_COL32(18, 22, 29, 245), glyph);
                            }
                        }
                    } else {
                        const float amount = static_cast<float>(row.periods.size()) /
                                             static_cast<float>(maxCount);
                        const Color color{
                            low.r + (high.r - low.r) * amount,
                            low.g + (high.g - low.g) * amount,
                            low.b + (high.b - low.b) * amount,
                            low.a + (high.a - low.a) * amount};
                        const float barWidth = profileWidth * amount;
                        const float x0 = profile->marketProfileSnapLeft()
                            ? panelX : panelX + profileWidth - barWidth;
                        dl->AddRectFilled({x0, y0}, {x0 + barWidth, y1}, toImU32(color));
                    }
                }
                const auto horizontal = [&](double price, const Color& color, float thickness,
                                            float x0, float x1) {
                    if (!std::isfinite(price) || price <= 0.0) return;
                    const float y = static_cast<float>(vp.yForPrice(price));
                    if (y >= plotY && y <= plotY + plotH) dl->AddLine({x0, y}, {x1, y}, toImU32(color), thickness);
                };
                if (profile->marketProfileShowPoc())
                    horizontal(profile->marketProfilePoc(), profile->marketProfilePocColor(), 2.0f, panelX, panelX + profileWidth);
                if (profile->marketProfileShowValueArea()) {
                    horizontal(profile->marketProfileVah(), profile->marketProfilePocColor(), 1.0f, panelX, panelX + profileWidth);
                    horizontal(profile->marketProfileVal(), profile->marketProfilePocColor(), 1.0f, panelX, panelX + profileWidth);
                }
                if (profile->marketProfileShowInitialBalance()) {
                    horizontal(profile->marketProfileIbHigh(), profile->marketProfileMarkerColor(), 1.0f, plotX, plotX + static_cast<float>(plt.w));
                    horizontal(profile->marketProfileIbLow(), profile->marketProfileMarkerColor(), 1.0f, plotX, plotX + static_cast<float>(plt.w));
                }
                if (profile->marketProfileShowOpenMidCurrent()) {
                    horizontal(profile->marketProfileOpen(), profile->marketProfileMarkerColor(), 1.0f, plotX, plotX + static_cast<float>(plt.w));
                    horizontal(profile->marketProfileMid(), profile->marketProfileMarkerColor(), 1.0f, plotX, plotX + static_cast<float>(plt.w));
                    horizontal(profile->marketProfileLast(), profile->marketProfileHighColor(), 1.0f, plotX, plotX + static_cast<float>(plt.w));
                }
            }
        }
        if (const auto* heatmap = dynamic_cast<const LiquidityHeatmapView*>(overlay.get())) {
            const auto& columns = heatmap->heatmapColumns();
            const auto& profile = heatmap->heatmapProfile();
            const double maxCell = heatmap->heatmapMaxCell();
            double maxBid = 0.0, maxAsk = 0.0;
            if (heatmap->heatmapShowProfile()) {
                for (const auto& row : profile) {
                    maxBid = std::max(maxBid, row.bidAverage);
                    maxAsk = std::max(maxAsk, row.askAverage);
                }
            }
            const auto& candles = chart.series().candles();
            const float profilePanelWidth = (heatmap->heatmapShowProfile() && !profile.empty())
                ? std::min(static_cast<float>(heatmap->heatmapProfileWidth()),
                           static_cast<float>(plt.w) * 0.35f)
                : 0.0f;
            const auto xForDepthTime = [&](TimestampNs time) {
                const auto it = std::lower_bound(candles.begin(), candles.end(), time,
                    [](const Candle& candle, TimestampNs value) { return candle.openTime < value; });
                const double span = static_cast<double>(chart.config().timeframe.nanoseconds());
                double index = 0.0;
                if (it == candles.begin()) {
                    index = static_cast<double>(time - it->openTime) / span;
                } else if (it == candles.end()) {
                    index = static_cast<double>(candles.size() - 1)
                        + static_cast<double>(time - candles.back().openTime) / span;
                } else {
                    const auto hi = static_cast<std::size_t>(it - candles.begin());
                    const auto lo = hi - 1;
                    const double elapsed = static_cast<double>(time - candles[lo].openTime);
                    const double between = static_cast<double>(it->openTime - candles[lo].openTime);
                    index = static_cast<double>(lo) + (between > 0.0 ? elapsed / between : 0.0);
                }
                return static_cast<float>(vp.xForIndex(index));
            };
            if (heatmap->heatmapShowCells() && maxCell > 0.0 && !candles.empty()) {
                const Color& bidColor = heatmap->heatmapBidColor();
                const Color& askColor = heatmap->heatmapAskColor();
                const float plotRight = plotX + static_cast<float>(plt.w);
                for (const auto& column : columns) {
                    for (const auto& cell : column.cells) {
                        const float x0 = std::max(plotX, xForDepthTime(cell.startTime) - 0.25f);
                        const float x1 = std::min(plotRight, xForDepthTime(cell.endTime) + 0.25f);
                        if (x1 <= x0) continue;
                        const float yA = static_cast<float>(vp.yForPrice(cell.highPrice));
                        const float yB = static_cast<float>(vp.yForPrice(cell.lowPrice));
                        const float y0 = std::max(plotY, std::min(yA, yB));
                        const float y1 = std::min(plotY + plotH, std::max(yA, yB));
                        if (y1 <= y0) continue;
                        const double total = cell.bidAverage + cell.askAverage;
                        if (total <= 0.0) continue;

                        const float shaped = std::pow(std::clamp(cell.intensity, 0.0f, 1.0f),
                                                      1.0f / std::max(0.25f, heatmap->heatmapIntensity()));
                        const float cellRight = x1;
                        const float alpha = heatmap->heatmapOpacity() * (0.025f + 0.68f * shaped);
                        const auto intensityColor = [shaped](const Color& color) {
                            const float glow = 0.18f + 0.82f * shaped;
                            return Color{color.r * glow, color.g * glow, color.b * glow, color.a};
                        };
                        const double threshold = heatmap->heatmapMinLiquidity();
                        const double bid = cell.bidAverage >= threshold ? cell.bidAverage : 0.0;
                        const double ask = cell.askAverage >= threshold ? cell.askAverage : 0.0;
                        const float rowH = std::max(1.0f, y1 - y0);
                        if (heatmap->heatmapShowBidAskSeparately()) {
                            const float splitY = y0 + rowH * 0.5f;
                            if (bid > 0.0)
                                dl->AddRectFilled({x0, splitY}, {cellRight, y1},
                                    toImU32(intensityColor(bidColor), alpha * static_cast<float>(bid / total) * 2.0f));
                            if (ask > 0.0)
                                dl->AddRectFilled({x0, y0}, {cellRight, splitY},
                                    toImU32(intensityColor(askColor), alpha * static_cast<float>(ask / total) * 2.0f));
                        } else {
                            const Color& sideColor = cell.bidAverage >= cell.askAverage ? bidColor : askColor;
                            if (total >= threshold)
                                dl->AddRectFilled({x0, y0}, {cellRight, y1}, toImU32(intensityColor(sideColor), alpha));
                        }
                    }
                }
            }
            if (!profile.empty() && (heatmap->heatmapShowProfile() || heatmap->heatmapShowWalls()
                                     || heatmap->heatmapShowPoc())) {
                double wallThreshold = 0.0;
                if (heatmap->heatmapShowWalls()) {
                    double mean = 0.0, variance = 0.0;
                    for (const auto& row : profile) mean += row.bidAverage + row.askAverage;
                    mean /= static_cast<double>(profile.size());
                    for (const auto& row : profile) {
                        const double difference = row.bidAverage + row.askAverage - mean;
                        variance += difference * difference;
                    }
                    wallThreshold = mean + heatmap->heatmapWallSigma()
                        * std::sqrt(variance / static_cast<double>(profile.size()));
                }
                const float panelWidth = profilePanelWidth > 0.0f ? profilePanelWidth
                    : std::min(static_cast<float>(heatmap->heatmapProfileWidth()),
                               static_cast<float>(plt.w) * 0.35f);
                const float panelRight = plotX + static_cast<float>(plt.w);
                if (heatmap->heatmapShowProfile() || heatmap->heatmapShowWalls()) for (const auto& row : profile) {
                    const float yA = static_cast<float>(vp.yForPrice(row.highPrice));
                    const float yB = static_cast<float>(vp.yForPrice(row.lowPrice));
                    const float y0 = std::max(plotY, std::min(yA, yB));
                    const float y1 = std::min(plotY + plotH, std::max(yA, yB));
                    if (y1 <= y0) continue;
                    if (heatmap->heatmapShowProfile() && (maxBid > 0.0 || maxAsk > 0.0)) {
                        const float rowHeight = y1 - y0;
                        const float bidWidth = panelWidth * static_cast<float>(row.bidAverage / std::max(maxBid, 1e-12));
                        const float askWidth = panelWidth * static_cast<float>(row.askAverage / std::max(maxAsk, 1e-12));
                        // Both sides grow leftward from the price-axis edge; split
                        // the price row vertically so the bid/ask colors stay distinct.
                        const float splitY = y0 + rowHeight * 0.5f;
                        if (bidWidth > 0.0f)
                            dl->AddRectFilled({panelRight - bidWidth, y0}, {panelRight, splitY},
                                              toImU32(heatmap->heatmapBidColor(), 0.52f));
                        if (askWidth > 0.0f)
                            dl->AddRectFilled({panelRight - askWidth, splitY}, {panelRight, y1},
                                              toImU32(heatmap->heatmapAskColor(), 0.52f));
                    }
                    const double total = row.bidAverage + row.askAverage;
                    if (heatmap->heatmapShowWalls() && total >= wallThreshold) {
                        const float y = (y0 + y1) * 0.5f;
                        dl->AddLine({plotX, y}, {plotX + static_cast<float>(plt.w), y},
                                    toImU32(heatmap->heatmapPocColor(), 0.65f), 1.0f);
                    }
                }
                if (heatmap->heatmapShowPoc()) {
                    const float y = static_cast<float>(vp.yForPrice(heatmap->heatmapPocPrice()));
                    if (y >= plotY && y <= plotY + plotH)
                        dl->AddLine({plotX, y}, {plotX + static_cast<float>(plt.w), y},
                                    toImU32(heatmap->heatmapPocColor()), 2.0f);
                }
            }
            if (heatmap->heatmapShowPriceTrace() && !candles.empty() && !columns.empty()) {
                std::vector<ImVec2> trace;
                trace.reserve(columns.size());
                const float traceCandleWidth = static_cast<float>(vp.pixelsPerCandle());
                for (const auto& column : columns) {
                    const auto it = std::lower_bound(candles.begin(), candles.end(), column.time,
                        [](const Candle& candle, TimestampNs time) { return candle.openTime < time; });
                    if (it == candles.end() || it->openTime != column.time) continue;
                    const auto index = static_cast<std::size_t>(it - candles.begin());
                    const float x = static_cast<float>(vp.xForIndex(static_cast<double>(index))) + traceCandleWidth * 0.5f;
                    if (x > plotX + static_cast<float>(plt.w)) continue;
                    const float y = static_cast<float>(vp.yForPrice(it->close));
                    if (y >= plotY - 2.0f && y <= plotY + plotH + 2.0f)
                        trace.emplace_back(x, y);
                }
                if (trace.size() > 1) {
                    const Color color = heatmap->heatmapPriceTraceColor();
                    dl->AddPolyline(trace.data(), static_cast<int>(trace.size()), toImU32(color),
                                    ImDrawFlags_None, 1.6f);
                }
            }
            if (heatmap->heatmapShowPressure() && heatmap->heatmapHasPressure()) {
                char label[80];
                const double bidPct = heatmap->heatmapBidPressure() * 100.0;
                std::snprintf(label, sizeof(label), "Book pressure  %.0f%% bid / %.0f%% ask", bidPct, 100.0 - bidPct);
                dl->AddText({plotX + 10.0f, plotY + 10.0f}, IM_COL32(230, 233, 240, 230), label);
            }
        }
        if (const auto* profile = dynamic_cast<const VisibleRangeProfile*>(overlay.get())) {
            const auto& levels = profile->profileLevels();
            double maxAbsDelta = 0.0;
            for (const DeltaProfileLevel& level : levels)
                maxAbsDelta = std::max(maxAbsDelta, std::abs(level.delta));
            if (maxAbsDelta > 0.0) {
                const float width = std::min(static_cast<float>(profile->profileWidthPixels()),
                                             static_cast<float>(plt.w));
                const float anchor = profile->profileSnapLeft()
                    ? plotX : plotX + static_cast<float>(plt.w);
                for (const DeltaProfileLevel& level : levels) {
                    if (!std::isfinite(level.delta) || level.delta == 0.0) continue;
                    const float barWidth = std::max(1.0f, width * static_cast<float>(
                        std::abs(level.delta) / maxAbsDelta));
                    const float x0 = profile->profileSnapLeft() ? anchor : anchor - barWidth;
                    const float x1 = x0 + barWidth;
                    float y0 = static_cast<float>(vp.yForPrice(level.highPrice));
                    float y1 = static_cast<float>(vp.yForPrice(level.lowPrice));
                    if (y1 < y0) std::swap(y0, y1);
                    // Leave a fine separator between adjacent rows, like a
                    // conventional footprint ladder, while retaining subpixel rows.
                    y1 = std::max(y0 + 1.0f, y1 - 0.75f);
                    const Color& color = level.delta > 0.0
                        ? profile->profilePositiveColor() : profile->profileNegativeColor();
                    dl->AddRectFilled({x0, y0}, {x1, y1}, toImU32(color));
                }
            }
        }
        if (const auto* stacked = dynamic_cast<const StackedImbalance*>(overlay.get())) {
            const float width = static_cast<float>(stacked->rectangleWidthPixels());
            for (const auto& rectangle : stacked->rectangles()) {
                const float left = static_cast<float>(vp.xForIndex(static_cast<double>(rectangle.candleIndex)));
                float y0 = static_cast<float>(vp.yForPrice(rectangle.highPrice));
                float y1 = static_cast<float>(vp.yForPrice(rectangle.lowPrice));
                if (y1 < y0) std::swap(y0, y1);
                dl->AddRectFilled({left, y0}, {left + width, y1}, toImU32(rectangle.color));
                dl->AddRect({left, y0}, {left + width, y1}, toImU32(rectangle.color),
                            0.0f, ImDrawFlags_None, 1.5f);
            }
        }
        const auto lns  = overlay->lines();
        const auto bnds = overlay->bands();
        drawBands(dl, bnds.data(), bnds.size(),
                  leftIndex, pixelsPerCandle, plotX, plotY, static_cast<float>(plt.w), plotH, vmin, vmax);
        drawLines(dl, lns.data(), lns.size(),
                  leftIndex, pixelsPerCandle, plotX, plotY, plotH, vmin, vmax);
        for (const auto& marker : overlay->markers()) {
            const float x = static_cast<float>(vp.xForIndex(static_cast<double>(marker.index)))
                          + static_cast<float>(pixelsPerCandle) * 0.5f;
            const float y = static_cast<float>(vp.yForPrice(marker.value));
            if (x < plotX - 10.0f || x > plotX + static_cast<float>(plt.w) + 10.0f
                || y < plotY - 12.0f || y > plotY + plotH + 12.0f) continue;
            const float direction = marker.pointsUp ? -1.0f : 1.0f;
            dl->AddTriangleFilled({x, y + direction * 8.0f},
                                  {x - 5.0f, y - direction * 1.0f},
                                  {x + 5.0f, y - direction * 1.0f}, toImU32(marker.color));
            dl->AddLine({x, y - direction * 1.0f}, {x, y - direction * 8.0f}, toImU32(marker.color), 2.0f);
        }
        if (const auto* institutional = dynamic_cast<const InstitutionalLevels*>(overlay.get());
            institutional && institutional->isCurrentSessionSelected()) {
            const float right = plotX + static_cast<float>(plt.w) - 4.0f;
            for (const IndicatorLine& line : lns) {
                if (line.points.empty()) continue;
                const std::string label = line.label.substr(0, line.label.find(" | "));
                const IndicatorPoint& start = line.points.front();
                const float x0 = std::max(plotX, static_cast<float>(vp.xForIndex(static_cast<double>(start.index))));
                const float y = static_cast<float>(vp.yForPrice(start.value));
                dl->AddLine({x0, y}, {right, y}, toImU32(line.color), line.lineWidth);
                const ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
                const ImVec2 textMin{right - textSize.x - 6.0f, y - textSize.y - 3.0f};
                dl->AddRectFilled({textMin.x - 2.0f, textMin.y - 1.0f},
                                  {right + 1.0f, y - 1.0f}, IM_COL32(13, 16, 21, 205), 2.0f);
                dl->AddText(textMin, toImU32(line.color), label.c_str());
            }
        }
        if (const auto& badge = overlay->statusBadge()) {
            const ImVec2 textSize = ImGui::CalcTextSize(badge->text.c_str());
            constexpr float padX = 10.0f;
            constexpr float padY = 6.0f;
            const float width = textSize.x + padX * 2.0f;
            const float height = textSize.y + padY * 2.0f;
            const float x = plotX + std::max(6.0f, static_cast<float>(plt.w) - width - 10.0f);
            const float y = plotY + 8.0f;
            dl->AddRectFilled({x, y}, {x + width, y + height}, toImU32(badge->fillColor), 5.0f);
            dl->AddRect({x, y}, {x + width, y + height}, IM_COL32(115, 125, 140, 185), 5.0f);
            dl->AddText({x + padX, y + padY}, toImU32(badge->textColor), badge->text.c_str());
        }
    }

    dl->PopClipRect();
}

void IndicatorOverlayRenderer::drawPanes(ImDrawList* dl,
                                          const Chart& chart,
                                          const ChartLayout& layout,
                                          const ChartStyle& style) const
{
    const ChartViewport& vp  = chart.viewport();
    const double leftIndex        = vp.leftIndex();
    const double pixelsPerCandle  = vp.pixelsPerCandle();

    const auto& panes = chart.panes();
    if (panes.size() != layout.panes.size()) {
        static std::array<std::size_t, 2> previousMismatch{~std::size_t{0}, ~std::size_t{0}};
        const std::array<std::size_t, 2> mismatch{panes.size(), layout.panes.size()};
        if (mismatch != previousMismatch) {
            log::warn("Indicator pane render skipped: chart panes=%zu layout panes=%zu",
                      mismatch[0], mismatch[1]);
            previousMismatch = mismatch;
        }
        return;
    }

    for (std::size_t pi = 0; pi < panes.size(); ++pi) {
        const IndicatorPane& pane   = panes[pi];
        const ChartLayout::PaneRect& pr = layout.panes[pi];
        if (!pane.visible || pr.plot.empty()) continue;

        const float plotX = static_cast<float>(pr.plot.x);
        const float plotY = static_cast<float>(pr.plot.y);
        const float plotW = static_cast<float>(pr.plot.w);
        const float plotH = static_cast<float>(pr.plot.h);
        const float axisX = static_cast<float>(pr.axis.x);
        const float axisW = static_cast<float>(pr.axis.w);
        const std::size_t firstVisibleIndex = static_cast<std::size_t>(std::max(0.0, std::floor(leftIndex)));
        const double rightIndex = leftIndex + static_cast<double>(plotW) / std::max(pixelsPerCandle, 1e-9);
        const std::size_t lastVisibleIndex = chart.series().empty() ? 0 : std::min(
            chart.series().size() - 1,
            static_cast<std::size_t>(std::max(0.0, std::ceil(rightIndex))));

        // A pane has its own value scale and axis, like the main price chart.
        // Combine visible series in this pane so a multi-series pane shares one scale.
        double vmin = std::numeric_limits<double>::max();
        double vmax = -std::numeric_limits<double>::max();
        for (const auto& ind : pane.indicators()) {
            if (!ind->visible) continue;
            double lo = 0.0, hi = 1.0;
            ind->computeVisibleValueRange(firstVisibleIndex, lastVisibleIndex, lo, hi);
            if (std::isfinite(lo) && std::isfinite(hi) && hi >= lo) {
                vmin = std::min(vmin, lo);
                vmax = std::max(vmax, hi);
            }
        }
        if (!std::isfinite(vmin) || !std::isfinite(vmax)) {
            vmin = 0.0; vmax = 1.0;
        }
        if (vmax <= vmin) {
            const double pad = std::max(std::abs(vmin) * 0.05, 0.5);
            vmin -= pad; vmax += pad;
        }

        // Draw pane and axis backgrounds in the shared charcoal palette.
        dl->AddRectFilled({plotX, plotY}, {plotX + plotW, plotY + plotH},
                          toImU32(style.background));
        dl->AddRectFilled({axisX, plotY}, {axisX + axisW, plotY + plotH},
                          toImU32(style.axisBackground));
        dl->AddLine({plotX, plotY}, {plotX + plotW, plotY},
                    toImU32(style.axisBorder), 1.0f);

        // Axis grid and values. Keep labels outside the plot clip.
        for (int tick = 0; tick <= 4; ++tick) {
            const double value = vmax - (vmax - vmin) * tick / 4.0;
            const float y = yForValue(value, vmin, vmax, plotY, plotH);
            if (tick > 0 && tick < 4) {
                dl->AddLine({plotX, y}, {plotX + plotW, y},
                            toImU32(style.grid, 0.5f), 1.0f);
            }
            char label[32];
            const double magnitude = std::abs(value);
            if (magnitude >= 1'000.0) {
                const double scale = magnitude >= 1'000'000'000.0 ? 1'000'000'000.0 :
                    magnitude >= 1'000'000.0 ? 1'000'000.0 : 1'000.0;
                const char* suffix = scale == 1'000.0 ? "K" : scale == 1'000'000.0 ? "M" : "B";
                char number[24];
                std::snprintf(number, sizeof(number), "%.2f", value / scale);
                std::string compact(number);
                while (!compact.empty() && compact.back() == '0') compact.pop_back();
                if (!compact.empty() && compact.back() == '.') compact.pop_back();
                std::snprintf(label, sizeof(label), "%s%s", compact.c_str(), suffix);
            } else std::snprintf(label, sizeof(label), "%.4g", value);
            const float labelY = std::clamp(y - 7.0f, plotY, plotY + std::max(0.0f, plotH - 14.0f));
            dl->AddText({axisX + 5.0f, labelY},
                        toImU32(style.axisText, 0.9f), label);
        }
        dl->AddLine({axisX, plotY}, {axisX, plotY + plotH},
                    toImU32(style.axisBorder), 1.0f);

        // Clip indicator graphics to the plot area, leaving the axis clean.
        dl->PushClipRect({plotX, plotY + 1.0f},
                         {plotX + plotW, plotY + plotH}, true);

        for (const auto& ind : pane.indicators()) {
            if (!ind->visible) continue;

            // Draw zero line if range crosses zero.
            if (vmin < 0.0 && vmax > 0.0) {
                const float zy = yForValue(0.0, vmin, vmax, plotY, plotH);
                dl->AddLine({plotX, zy}, {plotX + plotW, zy},
                            toImU32(style.grid, 0.7f), 0.5f);
            }

            const auto lns  = ind->lines();
            const auto bnds = ind->bands();
            const auto brs  = ind->bars();
            const auto cnds = ind->candles();

            drawCandles(dl, cnds.data(), cnds.size(), leftIndex, pixelsPerCandle, plotX, plotY, plotH, vmin, vmax);
            drawBars(dl, brs.data(), brs.size(),
                     leftIndex, pixelsPerCandle, plotX, plotY, plotH, vmin, vmax);
            drawBands(dl, bnds.data(), bnds.size(),
                      leftIndex, pixelsPerCandle, plotX, plotY, plotW, plotH, vmin, vmax);
            drawLines(dl, lns.data(), lns.size(),
                      leftIndex, pixelsPerCandle, plotX, plotY, plotH, vmin, vmax);
        }

        dl->PopClipRect();
    }
}

} // namespace vc
