#include "renderers/footprint/FootprintRenderer.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace vc {
namespace {
ImU32 toColor(const Color& color)
{
    return IM_COL32(static_cast<int>(color.r * 255.0f + 0.5f),
                    static_cast<int>(color.g * 255.0f + 0.5f),
                    static_cast<int>(color.b * 255.0f + 0.5f),
                    static_cast<int>(color.a * 255.0f + 0.5f));
}

void formatVolume(double value, char* output, std::size_t capacity, int significantDigits = 3)
{
    const double magnitude = std::abs(value);
    if (magnitude >= 1'000'000.0)
        std::snprintf(output, capacity, "%.*gM", significantDigits, value / 1'000'000.0);
    else if (magnitude >= 1'000.0)
        std::snprintf(output, capacity, "%.*gk", significantDigits, value / 1'000.0);
    else
        std::snprintf(output, capacity, "%.*g", significantDigits, value);
}
}

void FootprintRenderer::draw(ImDrawList* draw, const Chart& chart,
                             const ChartLayout& layout, const ChartStyle& style) const
{
    if ((!style.footprintEnabled && !style.clusterEnabled) || !draw || chart.series().empty()) return;

    draw->PushClipRect({static_cast<float>(layout.plot.x), static_cast<float>(layout.plot.y)},
                       {static_cast<float>(layout.plot.right()), static_cast<float>(layout.plot.bottom())}, true);
    const auto [first, last] = chart.viewport().visibleBaseRange(chart.series().size());
    for (std::size_t i = first; i <= last && i < chart.series().size(); ++i) {
        const Candle& candle = chart.series()[i];
        const FootprintLevels* levels = chart.footprintView().forCandle(candle.openTime);

        const float center = static_cast<float>(chart.viewport().xForIndex(static_cast<double>(i)));
        const float half = static_cast<float>(std::min(60.0,
            std::max(1.5, chart.viewport().pixelsPerCandle() * 0.47)));
        const float centerGap = std::min(8.0f, std::max(3.0f, half * 0.18f));
        const float columnHalf = half - centerGap * 0.5f;
        // Divide each candle's complete footprint range into equal price
        // bands. Small candles use fewer bands so the numbers stay readable;
        // tall candles are capped so a large range never becomes dozens of
        // rows. Raw footprint data remains untouched.
        FootprintLevels displayLevels;
        if (levels && !levels->empty()) {
            const std::int64_t firstTick = levels->front().firstPriceTick;
            const std::int64_t lastTick = levels->back().lastPriceTick;
            const std::uint64_t tickSpan = static_cast<std::uint64_t>(lastTick - firstTick) + 1u;
            const double lowPrice = static_cast<double>(firstTick) * kFootprintPriceTickSize;
            const double highPrice = static_cast<double>(lastTick + 1) * kFootprintPriceTickSize;
            const float priceRangePixels = std::abs(static_cast<float>(
                chart.viewport().yForPrice(lowPrice) - chart.viewport().yForPrice(highPrice)));
            const float fontSize = ImGui::GetFontSize();
            const float targetRowHeight = std::max(18.0f, fontSize + 3.0f);
            const std::size_t rowsForHeight = static_cast<std::size_t>(std::max(
                1.0f, std::floor(priceRangePixels / targetRowHeight)));
            constexpr std::size_t kMaxVisibleRows = 12;
            const std::size_t configuredMax = std::clamp<std::size_t>(
                style.footprintMaxLevels, 1, kMaxVisibleRows);
            const std::size_t rowCount = std::min({configuredMax, levels->size(),
                static_cast<std::size_t>(tickSpan), rowsForHeight});

            displayLevels.resize(rowCount);
            for (std::size_t row = 0; row < rowCount; ++row) {
                const auto lowOffset = tickSpan * row / rowCount;
                const auto highOffset = tickSpan * (row + 1) / rowCount;
                displayLevels[row].firstPriceTick = firstTick + static_cast<std::int64_t>(lowOffset);
                displayLevels[row].lastPriceTick = firstTick + static_cast<std::int64_t>(highOffset) - 1;
            }
            for (const auto& source : *levels) {
                const std::int64_t centerTick = source.firstPriceTick +
                    (source.lastPriceTick - source.firstPriceTick) / 2;
                const auto offset = static_cast<std::uint64_t>(std::clamp(
                    centerTick - firstTick, std::int64_t{0}, static_cast<std::int64_t>(tickSpan - 1)));
                const std::size_t row = std::min(rowCount - 1,
                    static_cast<std::size_t>(offset * rowCount / tickSpan));
                auto& target = displayLevels[row];
                target.buy += source.buy;
                target.sell += source.sell;
                if (source.largestBuyTradeQuantity > target.largestBuyTradeQuantity) {
                    target.largestBuyTradeQuantity = source.largestBuyTradeQuantity;
                    target.largestBuyTradeTime = source.largestBuyTradeTime;
                    target.largestBuyTradePrice = source.largestBuyTradePrice;
                }
                if (source.largestSellTradeQuantity > target.largestSellTradeQuantity) {
                    target.largestSellTradeQuantity = source.largestSellTradeQuantity;
                    target.largestSellTradeTime = source.largestSellTradeTime;
                    target.largestSellTradePrice = source.largestSellTradePrice;
                }
            }
            levels = &displayLevels;
        }
        if (style.clusterEnabled) {
            double peakDelta = 1.0;
            if (levels) for (const auto& level : *levels) peakDelta = std::max(peakDelta, std::abs(level.delta()));
            if (levels) for (const auto& level : *levels) {
                const float top = static_cast<float>(chart.viewport().yForPrice(static_cast<double>(level.lastPriceTick + 1) * 0.01));
                const float bottom = static_cast<float>(chart.viewport().yForPrice(static_cast<double>(level.firstPriceTick) * 0.01));
                if (bottom <= top) continue;
                const double delta = level.delta();
                const float width = half * static_cast<float>(std::sqrt(std::abs(delta) / peakDelta));
                const int alpha = static_cast<int>(35 + 210 * std::sqrt(std::abs(delta) / peakDelta));
                const ImU32 color = delta >= 0 ? IM_COL32(40, 170, 120, alpha) : IM_COL32(220, 70, 65, alpha);
                const float left = center + centerGap * 0.5f;
                const float right = left + width;
                draw->AddRectFilled({left, top}, {right, bottom}, color);
                char text[24]; formatVolume(delta, text, sizeof(text));
                draw->AddText({left + 5.0f, top + (bottom - top - ImGui::GetFontSize()) * 0.5f},
                              IM_COL32_WHITE, text);
            }
        } else {
        double peak = 1.0;
        if (levels) for (const auto& level : *levels) peak = std::max(peak, std::max(level.buy, level.sell));
        std::size_t pocIndex = 0;
        double pocVolume = 0.0;
        if (levels) {
            for (std::size_t row = 0; row < levels->size(); ++row) {
                const double total = (*levels)[row].buy + (*levels)[row].sell;
                if (total > pocVolume) { pocVolume = total; pocIndex = row; }
            }
        }

        if (levels) for (const auto& level : *levels) {
            const double low = static_cast<double>(level.firstPriceTick) * 0.01;
            const double high = static_cast<double>(level.lastPriceTick + 1) * 0.01;
            const float top = static_cast<float>(chart.viewport().yForPrice(high));
            const float bottom = static_cast<float>(chart.viewport().yForPrice(low));
            if (bottom <= top) continue;

            const int buyAlpha = static_cast<int>(35 + 210 * std::sqrt(level.buy / peak));
            const int sellAlpha = static_cast<int>(35 + 210 * std::sqrt(level.sell / peak));
            draw->AddRectFilled({center - half, top}, {center - centerGap * 0.5f, bottom}, IM_COL32(215, 54, 60, sellAlpha));
            draw->AddRectFilled({center + centerGap * 0.5f, top}, {center + half, bottom}, IM_COL32(215, 215, 220, buyAlpha));
            const ImU32 boundary = IM_COL32(18, 20, 24, 235);
            draw->AddRect({center - half, top}, {center - centerGap * 0.5f, bottom}, boundary, 0.0f, 0, 1.0f);
            draw->AddRect({center + centerGap * 0.5f, top}, {center + half, bottom}, boundary, 0.0f, 0, 1.0f);

            const float height = bottom - top;
            if (height < 6.0f || columnHalf < 6.0f) continue;
            char sell[24], buy[24];
            formatVolume(level.sell, sell, sizeof(sell));
            formatVolume(level.buy, buy, sizeof(buy));
            const float maxTextWidth = columnHalf - 6.0f;
            const float labelFontSize = ImGui::GetFontSize();
            const auto drawValue = [&](double value, float columnLeft, char* text, std::size_t capacity) {
                float textWidth = 0.0f;
                for (int digits = 3; digits >= 1; --digits) {
                    formatVolume(value, text, capacity, digits);
                    textWidth = ImGui::CalcTextSize(text).x;
                    if (textWidth <= maxTextWidth) break;
                }
                if (textWidth > maxTextWidth || height < labelFontSize * 0.70f) return;
                const float x = columnLeft + (columnHalf - textWidth) * 0.5f;
                const float y = top + (height - labelFontSize) * 0.5f;
                draw->AddText(nullptr, labelFontSize, {x, y}, IM_COL32_WHITE, text);
            };
            drawValue(level.sell, center - half, sell, sizeof(sell));
            drawValue(level.buy, center + centerGap * 0.5f, buy, sizeof(buy));
        }

        if (style.footprintShowPoc && levels && pocVolume > 0.0 && pocIndex < levels->size()) {
            const auto& poc = (*levels)[pocIndex];
            const float top = static_cast<float>(chart.viewport().yForPrice(
                static_cast<double>(poc.lastPriceTick + 1) * 0.01));
            const float bottom = static_cast<float>(chart.viewport().yForPrice(
                static_cast<double>(poc.firstPriceTick) * 0.01));
            if (bottom > top)
                draw->AddRect({center - half, top}, {center + half, bottom},
                              toColor(style.footprintPocColor), 0.0f, 0, 2.0f);
        }
        }

        // Keep the OHLC candle in the center gap, as in the reference chart.
        const float highY = static_cast<float>(chart.viewport().yForPrice(candle.high));
        const float lowY = static_cast<float>(chart.viewport().yForPrice(candle.low));
        const float openY = static_cast<float>(chart.viewport().yForPrice(candle.open));
        const float closeY = static_cast<float>(chart.viewport().yForPrice(candle.close));
        const ImU32 candleColor = toColor(candle.bullish() ? style.bullish : style.bearish);
        draw->AddLine({center, highY}, {center, lowY}, candleColor, 2.0f);
        float bodyTop = std::min(openY, closeY);
        float bodyBottom = std::max(openY, closeY);
        if (bodyBottom - bodyTop < 2.0f) bodyBottom = bodyTop + 2.0f;
        draw->AddRectFilled({center - centerGap * 0.5f, bodyTop},
                            {center + centerGap * 0.5f, bodyBottom}, candleColor);
        const float candleTop = std::min(highY, lowY);
        const float candleBottom = std::max(highY, lowY);
        if (!style.clusterEnabled)
            draw->AddRect({center - half, candleTop}, {center + half, candleBottom},
                          candleColor, 0.0f, 0, 1.0f);
    }
    draw->PopClipRect();
}

} // namespace vc
