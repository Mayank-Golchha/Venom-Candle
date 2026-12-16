#include "renderers/OptionsGraphRenderer.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>

#include <imgui.h>

namespace vc {
namespace {
struct SeriesSpec { const char* label; const char* field; ImU32 color; };
constexpr std::array<SeriesSpec, 5> kSeries{{
    {"Delta", "delta", IM_COL32(93, 178, 255, 255)},
    {"Gamma", "gamma", IM_COL32(255, 177, 75, 255)},
    {"Theta", "theta", IM_COL32(192, 136, 255, 255)},
    {"Vega", "vega", IM_COL32(72, 210, 173, 255)},
    {"Rho", "rho", IM_COL32(255, 111, 138, 255)},
}};

const std::optional<double>& valueFor(const OptionGreeks& row, std::size_t series)
{
    switch (series) {
    case 0: return row.delta;
    case 1: return row.gamma;
    case 2: return row.theta;
    case 3: return row.vega;
    default: return row.rho;
    }
}
}

void OptionsGraphRenderer::draw(ImDrawList* drawList, const Chart& chart, const ChartLayout& layout) const
{
    if (!drawList || layout.plot.empty()) return;
    const auto rows = chart.optionGreeks().rows();
    const ImVec2 panelMin{static_cast<float>(layout.bounds.x), static_cast<float>(layout.bounds.y)};
    const ImVec2 panelMax{static_cast<float>(layout.bounds.right()), static_cast<float>(layout.bounds.bottom())};
    drawList->AddRectFilled(panelMin, panelMax, IM_COL32(19, 20, 23, 255));
    drawList->AddRect(panelMin, panelMax, IM_COL32(48, 51, 58, 255));
    drawList->AddText({panelMin.x + 12.0f, panelMin.y + 8.0f}, IM_COL32(222, 225, 232, 255), "OPTION GREEKS");
    if (rows.empty()) {
        drawList->AddText({static_cast<float>(layout.plot.x + 10.0), static_cast<float>(layout.plot.y + 10.0)},
                          IM_COL32(145, 151, 162, 255), "Supply timestamped Greek values through Chart::updateOptionGreeks().");
        return;
    }

    const float left = static_cast<float>(layout.plot.x);
    const float top = static_cast<float>(layout.plot.y);
    const float width = static_cast<float>(layout.plot.w);
    const float height = static_cast<float>(layout.plot.h);
    constexpr float gap = 8.0f;
    const float trackHeight = std::max(24.0f, (height - gap * 4.0f) / 5.0f);
    const std::size_t stride = std::max<std::size_t>(1, rows.size() / std::max<std::size_t>(1, static_cast<std::size_t>(width)));

    drawList->PushClipRect({left, top}, {left + width, top + height}, true);
    for (std::size_t s = 0; s < kSeries.size(); ++s) {
        const float y0 = top + static_cast<float>(s) * (trackHeight + gap);
        const float y1 = std::min(top + height, y0 + trackHeight);
        drawList->AddLine({left, y1}, {left + width, y1}, IM_COL32(43, 46, 52, 255));
        drawList->AddText({left + 5.0f, y0 + 3.0f}, kSeries[s].color, kSeries[s].label);

        double minimum = std::numeric_limits<double>::max();
        double maximum = std::numeric_limits<double>::lowest();
        for (std::size_t i = 0; i < rows.size(); i += stride) {
            const auto& value = valueFor(rows[i], s);
            if (!value) continue;
            minimum = std::min(minimum, *value);
            maximum = std::max(maximum, *value);
        }
        if (minimum > maximum) continue;
        const double range = std::max(maximum - minimum, 1e-12);
        const float padTop = 7.0f, padBottom = 5.0f;
        bool havePrevious = false;
        ImVec2 previous{};
        for (std::size_t i = 0; i < rows.size(); i += stride) {
            const auto& value = valueFor(rows[i], s);
            if (!value) { havePrevious = false; continue; }
            const float x = left + static_cast<float>(i) / static_cast<float>(std::max<std::size_t>(rows.size() - 1, 1)) * width;
            const float y = y1 - padBottom - static_cast<float>((*value - minimum) / range) * (trackHeight - padTop - padBottom);
            const ImVec2 current{x, y};
            if (havePrevious) drawList->AddLine(previous, current, kSeries[s].color, 1.5f);
            previous = current;
            havePrevious = true;
        }
        const auto& last = valueFor(rows.back(), s);
        if (last) {
            char valueText[48];
            std::snprintf(valueText, sizeof(valueText), "%.5g", *last);
            const ImVec2 textSize = ImGui::CalcTextSize(valueText);
            drawList->AddText({left + width - textSize.x - 5.0f, y0 + 3.0f}, kSeries[s].color, valueText);
        }
    }
    drawList->PopClipRect();
}

} // namespace vc
