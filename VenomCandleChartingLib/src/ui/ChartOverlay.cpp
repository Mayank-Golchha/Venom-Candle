#include "ui/ChartOverlay.h"

#include <imgui.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>

#include "charts/AxisTicks.h"
#include "utils/Format.h"
#include "utils/TimeUtils.h"

namespace vc {
namespace {

ImVec2 toImVec2(double x, double y)
{
    return ImVec2(static_cast<float>(x), static_cast<float>(y));
}

ImU32 toColor(const Color& color)
{
    return IM_COL32(static_cast<int>(color.r * 255.0f + 0.5f),
                    static_cast<int>(color.g * 255.0f + 0.5f),
                    static_cast<int>(color.b * 255.0f + 0.5f),
                    static_cast<int>(color.a * 255.0f + 0.5f));
}

// Draws a dashed line segment.
void dashedLine(ImDrawList* dl, ImVec2 a, ImVec2 b,
                ImU32 color, float dash = 4.0f, float gap = 4.0f)
{
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len <= 0.0f) return;

    const float nx = dx / len;
    const float ny = dy / len;
    for (float t = 0.0f; t < len; t += dash + gap) {
        const float end = std::min(t + dash, len);
        dl->AddLine(ImVec2(a.x + nx * t,   a.y + ny * t),
                    ImVec2(a.x + nx * end, a.y + ny * end),
                    color, 1.0f);
    }
}

std::string candleTimeRemaining(const Timeframe& timeframe)
{
    using namespace std::chrono;
    const TimestampNs now = duration_cast<nanoseconds>(
        system_clock::now().time_since_epoch()).count();
    const TimestampNs interval = timeframe.nanoseconds();
    const TimestampNs elapsed = now - timeframe.bucketStart(now);
    const std::int64_t seconds = std::max<std::int64_t>(
        0, (interval - elapsed + 999'999'999LL) / 1'000'000'000LL);
    const std::int64_t hours = seconds / 3'600;
    const std::int64_t minutes = (seconds / 60) % 60;
    const std::int64_t remainingSeconds = seconds % 60;
    char text[32];
    if (hours > 0) {
        std::snprintf(text, sizeof(text), "%02lld:%02lld:%02lld",
                      static_cast<long long>(hours), static_cast<long long>(minutes),
                      static_cast<long long>(remainingSeconds));
    } else {
        std::snprintf(text, sizeof(text), "%02lld:%02lld",
                      static_cast<long long>(seconds / 60),
                      static_cast<long long>(remainingSeconds));
    }
    return text;
}

// Draws the last-price horizontal line + price badge on the price axis.
void drawLastPriceLine(ImDrawList* dl,
                       const Chart& chart,
                       const ChartLayout& layout,
                       const ChartStyle& style)
{
    const CandleSeries& series = chart.series();
    if (series.empty()) return;

    const ChartViewport& viewport = chart.viewport();
    const Candle& last = series.back();
    const double price = last.close;
    const double y = viewport.yForPrice(price);

    const Rect& plot      = layout.plot;
    const Rect& priceAxis = layout.priceAxis;

    if (y < plot.y - 1.0 || y > plot.bottom() + 1.0) return;

    // Color matches candle direction.
    const ImU32 lineCol = toColor(last.bullish() ? style.bullish : style.bearish);

    // Dashed line across the full plot width.
    dl->PushClipRect(toImVec2(plot.x, plot.y),
                     toImVec2(plot.right(), plot.bottom()), false);
    dashedLine(dl,
               ImVec2(static_cast<float>(plot.x), static_cast<float>(y)),
               ImVec2(static_cast<float>(plot.right()), static_cast<float>(y)),
               lineCol, 6.0f, 4.0f);
    dl->PopClipRect();

    // Price badge on the price axis.
    const std::string label = format::price(price, 0.01);
    const std::string countdown = candleTimeRemaining(chart.config().timeframe);
    const float lineH = ImGui::GetTextLineHeight();
    const ImVec2 priceSize = ImGui::CalcTextSize(label.c_str());
    const ImVec2 countdownSize = ImGui::CalcTextSize(countdown.c_str());
    const float priceBadgeH = std::max(lineH, priceSize.y) + 6.0f;
    const float countdownBadgeH = std::max(lineH, countdownSize.y) + 6.0f;
    const float combinedHeight = priceBadgeH + countdownBadgeH;
    const float priceBadgeY0 = std::clamp(static_cast<float>(y) - priceBadgeH * 0.5f,
        static_cast<float>(priceAxis.y),
        static_cast<float>(priceAxis.bottom()) - combinedHeight);
    const float countdownBadgeY0 = priceBadgeY0 + priceBadgeH;
    const float badgeX0 = static_cast<float>(priceAxis.x) + 1.0f;
    const float badgeX1 = static_cast<float>(priceAxis.right());

    dl->AddRectFilled(ImVec2(badgeX0, priceBadgeY0), ImVec2(badgeX1, countdownBadgeY0),
                      lineCol, 2.0f);
    dl->AddText(ImVec2(badgeX0 + 6.0f, priceBadgeY0 + 3.0f),
                IM_COL32(10, 10, 10, 255), label.c_str());
    dl->AddRectFilled(ImVec2(badgeX0, countdownBadgeY0),
                      ImVec2(badgeX1, countdownBadgeY0 + countdownBadgeH),
                      IM_COL32_WHITE, 2.0f);
    dl->AddText(ImVec2(badgeX0 + 6.0f, countdownBadgeY0 + 3.0f),
                IM_COL32(20, 20, 20, 255), countdown.c_str());

    // Small triangle / tick mark where the line meets the axis border.
    const float midY = static_cast<float>(y);
    const float tx = static_cast<float>(plot.right());
    dl->AddTriangleFilled(ImVec2(tx, midY),
                          ImVec2(tx + 5.0f, midY - 4.0f),
                          ImVec2(tx + 5.0f, midY + 4.0f),
                          lineCol);
}

} // namespace

// ---------------------------------------------------------------------------

OverlayAction ChartOverlay::draw(const Chart& chart,
                                 const ChartLayout& layout,
                                 const AppConfig& config,
                                 const RenderStats& stats,
                                 std::span<const ChartEventTag> eventTags,
                                 bool interactive)
{
    OverlayAction action;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ChartViewport& viewport = chart.viewport();
    const CandleSeries& series    = chart.series();
    const ChartStyle& style       = config.style;
    const UiConfig& ui            = config.ui;

    const ImU32 axisBackground = toColor(style.axisBackground);
    const ImU32 axisText       = toColor(style.axisText);
    const ImU32 axisBorder     = toColor(style.axisBorder);
    const ImU32 hudText        = toColor(style.hudText);
    const ImU32 hudBackground  = toColor(style.hudBackground);

    const Rect& plot      = layout.plot;
    const Rect& priceAxis = layout.priceAxis;
    const Rect& timeAxis  = layout.timeAxis;

    // -----------------------------------------------------------------------
    // Axis backgrounds
    // -----------------------------------------------------------------------
    dl->AddRectFilled(toImVec2(priceAxis.x, priceAxis.y),
                      toImVec2(priceAxis.right(), priceAxis.bottom()),
                      axisBackground);
    dl->AddRectFilled(toImVec2(timeAxis.x, timeAxis.y),
                      toImVec2(timeAxis.right(), timeAxis.bottom()),
                      axisBackground);
    dl->AddRectFilled(toImVec2(layout.corner.x, layout.corner.y),
                      toImVec2(layout.corner.right(), layout.corner.bottom()),
                      axisBackground);

    // Axis border lines.
    dl->AddLine(toImVec2(plot.right(), plot.y),
                toImVec2(plot.right(), plot.bottom()), axisBorder, 1.0f);
    dl->AddLine(toImVec2(plot.x, plot.bottom()),
                toImVec2(plot.right(), plot.bottom()), axisBorder, 1.0f);

    // -----------------------------------------------------------------------
    // Tick generation
    // -----------------------------------------------------------------------
    const PriceTicks priceTicks = computePriceTicks(viewport.priceMin(),
                                                    viewport.priceMax(),
                                                    plot.h,
                                                    style.minPriceLabelSpacing);
    const TimeTicks timeTicks = computeTimeTicks(series,
                                                 viewport.leftIndex(),
                                                 viewport.pixelsPerCandle(),
                                                 plot.w,
                                                 style.minTimeLabelSpacing);
    TimestampNs visibleSpan = 0;
    if (series.size() > 1) {
        const auto [first, last] = viewport.visibleBaseRange(series.size());
        visibleSpan = series[last].openTime - series[first].openTime;
    }

    // -----------------------------------------------------------------------
    // Price axis labels
    // -----------------------------------------------------------------------
    dl->PushClipRect(toImVec2(priceAxis.x, priceAxis.y),
                     toImVec2(priceAxis.right(), priceAxis.bottom()), true);
    for (std::size_t i = 0; i < priceTicks.count; ++i) {
        const double y = viewport.yForPrice(priceTicks.values[i]);
        if (y < plot.y - 1.0 || y > plot.bottom() + 1.0) continue;

        dl->AddLine(toImVec2(plot.right(), y),
                    toImVec2(plot.right() + 4.0, y), axisBorder, 1.0f);

        const std::string label = format::price(priceTicks.values[i], priceTicks.step);
        const ImVec2 sz = ImGui::CalcTextSize(label.c_str());
        dl->AddText(toImVec2(priceAxis.x + 6.0, y - sz.y * 0.5),
                    axisText, label.c_str());
    }
    dl->PopClipRect();

    // -----------------------------------------------------------------------
    // Time axis labels
    // -----------------------------------------------------------------------
    dl->PushClipRect(toImVec2(timeAxis.x, timeAxis.y - 19.0),
                     toImVec2(timeAxis.right(), timeAxis.bottom()), true);
    for (std::size_t i = 0; i < timeTicks.count; ++i) {
        const double x = viewport.xForIndex(
            static_cast<double>(timeTicks.ticks[i].index));
        if (x < plot.x || x > plot.right()) continue;

        dl->AddLine(toImVec2(x, plot.bottom()),
                    toImVec2(x, plot.bottom() + 4.0), axisBorder, 1.0f);

        const std::string label = timeutil::formatAxisLabel(
            timeTicks.ticks[i].time, visibleSpan, ui.timezoneOffsetMinutes);
        const ImVec2 sz = ImGui::CalcTextSize(label.c_str());
        dl->AddText(toImVec2(x - sz.x * 0.5,
                             timeAxis.y + (timeAxis.h - sz.y) * 0.5),
                    axisText, label.c_str());
    }

    if (!series.empty() && !eventTags.empty()) {
        const auto [visibleFirst, visibleLast] = viewport.visibleBaseRange(series.size());
        const ImU32 markerText = IM_COL32(245, 255, 252, 255);
        for (const auto& event : eventTags) {
            if (event.date.size() != 10 || event.label.empty()) continue;
            const int year = std::stoi(event.date.substr(0, 4));
            const unsigned month = static_cast<unsigned>(std::stoi(event.date.substr(5, 2)));
            const unsigned day = static_cast<unsigned>(std::stoi(event.date.substr(8, 2)));
            if (month < 1 || month > 12 || day < 1 || day > 31) continue;
            const auto eventDay = std::chrono::sys_days(std::chrono::year{year} /
                std::chrono::month{month} / std::chrono::day{day});
            const TimestampNs eventTime = std::chrono::duration_cast<std::chrono::nanoseconds>(
                eventDay.time_since_epoch()).count();
            const auto& candles = series.candles();
            auto candle = std::lower_bound(candles.begin(), candles.end(), eventTime,
                [](const Candle& item, TimestampNs time) { return item.openTime < time; });
            std::size_t candleIndex = static_cast<std::size_t>(candle - candles.begin());
            if (candleIndex >= candles.size()) candleIndex = candles.size() - 1;
            if (candleIndex < visibleFirst || candleIndex > visibleLast) continue;
            const float cx = static_cast<float>(viewport.xForIndex(static_cast<double>(candleIndex)));
            const float cy = static_cast<float>(timeAxis.y - 10.5);
            constexpr float radius = 8.5f;
            const ImU32 markerFill = IM_COL32(event.red, event.green, event.blue, 245);
            dl->AddCircleFilled(ImVec2(cx, cy), radius, markerFill, 20);
            const ImVec2 textSize = ImGui::CalcTextSize(event.label.c_str());
            dl->AddText(ImVec2(cx - textSize.x * 0.5f, cy - textSize.y * 0.5f), markerText, event.label.c_str());

            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const float dx = mouse.x - cx;
            const float dy = mouse.y - cy;
            if (interactive && dx * dx + dy * dy <= (radius + 2.0f) * (radius + 2.0f)) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    m_resultPopupTitle = event.title;
                    m_resultPopupDate = event.details.empty() ? event.date : event.details;
                    m_resultPopupX = cx + 8.0f;
                    m_resultPopupY = static_cast<float>(timeAxis.y) - 48.0f;
                    m_resultPopupOpen = true;
                }
            }
        }
    }
    dl->PopClipRect();

    if (m_resultPopupOpen) {
        ImGui::SetNextWindowPos(ImVec2(m_resultPopupX, m_resultPopupY), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(250.0f, 0.0f), ImGuiCond_Always);
        if (ImGui::Begin("Result announcement##quarterly_result", &m_resultPopupOpen,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse)) {
            ImGui::TextUnformatted(m_resultPopupTitle.c_str());
            ImGui::TextWrapped("%s", m_resultPopupDate.c_str());
        }
        ImGui::End();
    }

    // -----------------------------------------------------------------------
    // Last-price line (TradingView style)
    // -----------------------------------------------------------------------
    drawLastPriceLine(dl, chart, layout, style);

    // -----------------------------------------------------------------------
    // Crosshair
    // -----------------------------------------------------------------------
    const ImGuiIO& io      = ImGui::GetIO();
    const bool mouseInPlot = plot.contains(io.MousePos.x, io.MousePos.y);

    if (ui.showCrosshair && mouseInPlot) {
        const ImVec2 mouse  = io.MousePos;
        const ImU32 chColor = toColor(style.crosshair);

        dashedLine(dl, ImVec2(mouse.x, static_cast<float>(plot.y)),
                       ImVec2(mouse.x, static_cast<float>(plot.bottom())), chColor);
        dashedLine(dl, ImVec2(static_cast<float>(plot.x), mouse.y),
                       ImVec2(static_cast<float>(plot.right()), mouse.y), chColor);

        // Price label on the price axis.
        const double hoveredPrice = viewport.priceAtY(mouse.y);
        const std::string priceLabel = format::price(hoveredPrice, priceTicks.step);
        const ImVec2 pSz = ImGui::CalcTextSize(priceLabel.c_str());
        const float lh   = pSz.y + 6.0f;
        const float lt   = mouse.y - lh * 0.5f;
        const float lx0  = static_cast<float>(priceAxis.x) + 1.0f;
        const float lx1  = static_cast<float>(priceAxis.right());
        dl->AddRectFilled(ImVec2(lx0, lt), ImVec2(lx1, lt + lh),
                          hudBackground, 2.0f);
        dl->AddRect(ImVec2(lx0, lt), ImVec2(lx1, lt + lh), axisBorder, 2.0f);
        dl->AddText(ImVec2(lx0 + 6.0f, lt + 3.0f), hudText, priceLabel.c_str());

        // Time label on the time axis.
        if (!series.empty()) {
            const std::size_t idx = std::min<std::size_t>(
                static_cast<std::size_t>(
                    std::max(0.0, std::round(viewport.indexAtX(mouse.x)))),
                series.size() - 1);
            const std::string timeLabel = timeutil::formatAxisLabel(
                series[idx].openTime, visibleSpan, ui.timezoneOffsetMinutes);
            const ImVec2 tSz = ImGui::CalcTextSize(timeLabel.c_str());
            const float lw   = tSz.x + 12.0f;
            const float lleft = std::clamp(mouse.x - lw * 0.5f,
                static_cast<float>(timeAxis.x),
                static_cast<float>(timeAxis.right() - lw));
            dl->AddRectFilled(toImVec2(lleft, timeAxis.y + 1.0),
                              ImVec2(lleft + lw, static_cast<float>(timeAxis.bottom())),
                              hudBackground, 2.0f);
            dl->AddRect(toImVec2(lleft, timeAxis.y + 1.0),
                        ImVec2(lleft + lw, static_cast<float>(timeAxis.bottom())),
                        axisBorder, 2.0f);
            dl->AddText(ImVec2(lleft + 6.0f,
                               static_cast<float>(timeAxis.y) +
                               (static_cast<float>(timeAxis.h) - tSz.y) * 0.5f),
                        hudText, timeLabel.c_str());
        }
    }

    // -----------------------------------------------------------------------
    // OHLC legend (top-left corner of the plot)
    // -----------------------------------------------------------------------
    if (ui.showOhlcLegend && !series.empty()) {
        std::size_t idx = series.size() - 1;
        if (mouseInPlot) {
            idx = std::min<std::size_t>(
                static_cast<std::size_t>(
                    std::max(0.0, std::round(
                        viewport.indexAtX(io.MousePos.x)))),
                series.size() - 1);
        }
        const Candle& c = series[idx];
        const ImU32 valColor = toColor(c.bullish() ? style.bullish : style.bearish);

        char header[160];
        std::snprintf(header, sizeof(header), "%s  %s",
                      chart.config().symbol.c_str(),
                      chart.config().timeframe.toString().c_str());

        char values[256];
        std::snprintf(values, sizeof(values),
                      "O %s   H %s   L %s   C %s   V %s",
                      format::price(c.open,   priceTicks.step).c_str(),
                      format::price(c.high,   priceTicks.step).c_str(),
                      format::price(c.low,    priceTicks.step).c_str(),
                      format::price(c.close,  priceTicks.step).c_str(),
                      format::price(c.volume, 1.0).c_str());

        const ImVec2 hSz   = ImGui::CalcTextSize(header);
        const ImVec2 vSz   = ImGui::CalcTextSize(values);
        const float  lineH = ImGui::GetTextLineHeight();
        const float  w     = std::max(hSz.x, vSz.x) + 18.0f;
        const float  h     = lineH * 2.0f + 14.0f;

        dl->AddRectFilled(toImVec2(plot.x + 8.0, plot.y + 6.0),
                          ImVec2(static_cast<float>(plot.x) + 8.0f + w,
                                 static_cast<float>(plot.y) + 6.0f + h),
                          hudBackground, 3.0f);
        dl->AddText(toImVec2(plot.x + 16.0, plot.y + 10.0), hudText, header);
        dl->AddText(toImVec2(plot.x + 16.0, plot.y + 10.0 + lineH), valColor, values);
    }

    // -----------------------------------------------------------------------
    // Stats HUD (top-right corner)
    // -----------------------------------------------------------------------
    if (ui.showStats) {
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "%zu visible / %zu total  |  LOD %u  |  %zu instances  |  %.1f FPS",
                      stats.visibleCandles, stats.totalCandles,
                      stats.lodLevel, stats.instances, stats.fps);

        const ImVec2 sz = ImGui::CalcTextSize(buf);
        const float  x  = static_cast<float>(plot.right()) - sz.x - 10.0f;
        const float  y  = static_cast<float>(plot.y)       + 8.0f;
        dl->AddRectFilled(ImVec2(x - 6.0f, y - 3.0f),
                          ImVec2(x + sz.x + 6.0f, y + sz.y + 3.0f),
                          hudBackground, 3.0f);
        dl->AddText(ImVec2(x, y), toColor(style.axisText), buf);
    }

    // -----------------------------------------------------------------------
    // Right-click context menu
    // -----------------------------------------------------------------------
    const bool rightClickOnPlot = interactive &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Right)
        && !io.WantCaptureMouse
        && plot.contains(io.MousePos.x, io.MousePos.y);

    if (interactive) {
        if (rightClickOnPlot) {
            ImGui::OpenPopup("##chart_ctx");
        }

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,   ImVec2(8.0f, 7.0f));
        if (ImGui::BeginPopup("##chart_ctx")) {
            ImGui::TextDisabled("Chart");
            ImGui::Separator();

            if (ImGui::MenuItem("Chart Settings...")) {
                action.openSettings = true;
            }
            ImGui::Separator();

            if (ImGui::MenuItem("  Reset View")) {
                action.resetView = true;
            }

            ImGui::EndPopup();
        }
        ImGui::PopStyleVar(2);
    }

    return action;
}

} // namespace vc
