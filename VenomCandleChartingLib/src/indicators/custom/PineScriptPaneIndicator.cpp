#include "indicators/custom/PineScriptPaneIndicator.h"
#include "indicators/custom/PineScriptOverlayIndicator.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <string_view>
#include <utility>
#include <vector>

#include "data/CandleSeries.h"
#include "pine/engine.hpp"

namespace vc {
namespace {

Color plotColor(const pine::Value& value)
{
    if (!value.isColor() && !value.isString()) return {0.92f, 0.72f, 0.25f, 1.0f};
    const std::string text = value.toString();
    if (text.size() == 7 || text.size() == 9) {
        if (text.front() != '#') return {0.92f, 0.72f, 0.25f, 1.0f};
        unsigned rgba = 0;
        const auto result = std::from_chars(text.data() + 1, text.data() + text.size(), rgba, 16);
        if (result.ec != std::errc{} || result.ptr != text.data() + text.size())
            return {0.92f, 0.72f, 0.25f, 1.0f};
        if (text.size() == 7) rgba = (rgba << 8) | 0xffu;
        return {static_cast<float>((rgba >> 24) & 0xffu) / 255.0f,
                static_cast<float>((rgba >> 16) & 0xffu) / 255.0f,
                static_cast<float>((rgba >> 8) & 0xffu) / 255.0f,
                static_cast<float>(rgba & 0xffu) / 255.0f};
    }
    if (text == "red") return {0.92f, 0.28f, 0.30f, 1.0f};
    if (text == "green" || text == "lime") return {0.20f, 0.78f, 0.45f, 1.0f};
    if (text == "blue") return {0.30f, 0.55f, 0.95f, 1.0f};
    if (text == "orange") return {1.0f, 0.58f, 0.18f, 1.0f};
    if (text == "aqua") return {0.20f, 0.82f, 0.86f, 1.0f};
    if (text == "yellow") return {0.96f, 0.85f, 0.24f, 1.0f};
    if (text == "white") return {1.0f, 1.0f, 1.0f, 1.0f};
    if (text == "black") return {0.08f, 0.08f, 0.08f, 1.0f};
    return {0.92f, 0.72f, 0.25f, 1.0f};
}

struct PlotSeries {
    std::string label;
    std::string style;
    Color color{0.92f, 0.72f, 0.25f, 1.0f};
    bool hasColor = false;
    std::vector<IndicatorPoint> points;
    std::vector<IndicatorBar> bars;
};

bool evaluatePine(const std::shared_ptr<pine::Program>& program, const CandleSeries& series,
                  const FootprintView& footprints, std::vector<IndicatorLine>& lines,
                  std::vector<IndicatorBar>& bars, std::string& error)
{
    lines.clear();
    bars.clear();
    error.clear();
    if (!program || series.empty()) return true;

    try {
        std::vector<pine::Bar> inputs;
        inputs.reserve(series.size());
        for (const Candle& candle : series.candles()) {
            pine::Bar bar;
            bar.open = candle.open;
            bar.high = candle.high;
            bar.low = candle.low;
            bar.close = candle.close;
            bar.volume = candle.volume;
            bar.time = candle.openTime / 1'000'000'000LL;
            double buy = 0.0;
            double sell = 0.0;
            if (const FootprintLevels* levels = footprints.forCandle(candle.openTime)) {
                for (const FootprintLevel& level : *levels) {
                    buy += std::max(0.0, level.buy);
                    sell += std::max(0.0, level.sell);
                }
            }
            bar.setOrderFlow(buy, sell);
            inputs.push_back(bar);
        }

        pine::Engine engine(program);
        engine.run(inputs);
        if (engine.hasErrors()) {
            const auto diagnostics = engine.diagnostics().all();
            error = diagnostics.empty() ? "Pine runtime error" : diagnostics.front().toString();
            return false;
        }

        std::map<std::size_t, PlotSeries> plots;
        for (const pine::PlotRecord& record : engine.plots()) {
            if (record.barIndex >= series.size() || !record.value.isNumber() ||
                !std::isfinite(record.value.asNumber())) continue;
            PlotSeries& plot = plots[record.plotIndex];
            if (plot.label.empty()) {
                plot.label = record.title.empty() ? "Pine Plot " + std::to_string(record.plotIndex + 1)
                                                  : record.title;
                plot.style = record.style;
            }
            const Color color = plotColor(record.color);
            if (record.style == "histogram" || record.style == "columns") {
                plot.bars.push_back({record.barIndex, record.value.asNumber(), color});
            } else {
                if (!plot.hasColor) {
                    plot.color = color;
                    plot.hasColor = true;
                }
                plot.points.push_back({record.barIndex, record.value.asNumber()});
            }
        }

        for (auto& [index, plot] : plots) {
            (void)index;
            if (!plot.bars.empty()) {
                bars.insert(bars.end(), plot.bars.begin(), plot.bars.end());
            } else if (!plot.points.empty()) {
                IndicatorLine line;
                line.label = std::move(plot.label);
                line.color = plot.color;
                line.points = std::move(plot.points);
                line.stepped = plot.style == "stepline" || plot.style == "linebr";
                lines.push_back(std::move(line));
            }
        }
        return true;
    } catch (const std::exception& exception) {
        error = std::string("Pine runtime error: ") + exception.what();
    } catch (...) {
        error = "Pine runtime error: unknown failure";
    }
    lines.clear();
    bars.clear();
    return false;
}

std::string conciseError(std::string_view error)
{
    constexpr std::size_t maxLength = 140;
    if (error.size() <= maxLength) return std::string(error);
    return std::string(error.substr(0, maxLength - 3)) + "...";
}

} // namespace

PineScriptPaneIndicator::PineScriptPaneIndicator(std::shared_ptr<pine::Program> program,
                                                 std::string scriptName)
    : m_program(std::move(program)), m_scriptName(std::move(scriptName))
{
}

void PineScriptPaneIndicator::computeAll(const CandleSeries& series,
                                         const FootprintView& footprints)
{
    (void)evaluatePine(m_program, series, footprints, m_pendingLines, m_pendingBars, m_runtimeError);
}

std::string PineScriptPaneIndicator::legendLabel(const CandleSeries& series) const
{
    if (!m_runtimeError.empty()) return m_scriptName + ": Error - " + conciseError(m_runtimeError);
    return PaneIndicator::legendLabel(series);
}

void PineScriptPaneIndicator::computeValueRange(double& outMin, double& outMax) const
{
    outMin = 0.0;
    outMax = 0.0;
    for (const IndicatorLine& line : lines()) {
        for (const IndicatorPoint& point : line.points) {
            outMin = std::min(outMin, point.value);
            outMax = std::max(outMax, point.value);
        }
    }
    for (const IndicatorBar& bar : bars()) {
        outMin = std::min(outMin, bar.value);
        outMax = std::max(outMax, bar.value);
    }
    const double pad = std::max(std::abs(outMin), std::abs(outMax)) * 0.05;
    if (pad > 0.0) { outMin -= pad; outMax += pad; }
    else { outMin = -1.0; outMax = 1.0; }
}

PineScriptOverlayIndicator::PineScriptOverlayIndicator(std::shared_ptr<pine::Program> program,
                                                       std::string scriptName)
    : m_program(std::move(program)), m_scriptName(std::move(scriptName))
{
}

void PineScriptOverlayIndicator::computeAll(const CandleSeries& series,
                                            const FootprintView& footprints)
{
    std::vector<IndicatorBar> ignoredBars;
    (void)evaluatePine(m_program, series, footprints, m_pendingLines, ignoredBars, m_runtimeError);
    if (!m_runtimeError.empty()) {
        OverlayStatusBadge badge;
        badge.text = "Pine error: " + conciseError(m_runtimeError);
        badge.fillColor = {0.42f, 0.16f, 0.18f, 0.96f};
        badge.textColor = {1.0f, 0.82f, 0.82f, 1.0f};
        setPendingStatusBadge(std::move(badge));
    }
}

std::string PineScriptOverlayIndicator::legendLabel(const CandleSeries& series) const
{
    if (!m_runtimeError.empty()) return m_scriptName + ": Error - " + conciseError(m_runtimeError);
    return OverlayIndicator::legendLabel(series);
}

} // namespace vc
