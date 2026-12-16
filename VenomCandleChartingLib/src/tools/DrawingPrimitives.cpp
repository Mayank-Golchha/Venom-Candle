#include "tools/DrawingPrimitives.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

#include <imgui.h>

#include "charts/ChartViewport.h"
#include "data/CandleSeries.h"
#include "indicators/builtin/overlay/MarketProfileRender.h"

namespace vc::tools {
namespace {

ImU32 color32(Color c, int alpha = -1)
{
    return IM_COL32(static_cast<int>(c.r * 255.0f), static_cast<int>(c.g * 255.0f),
                    static_cast<int>(c.b * 255.0f), alpha >= 0 ? alpha : static_cast<int>(c.a * 255.0f));
}

ImVec2 screenPoint(const ToolPoint& p, const Chart& chart)
{
    return {static_cast<float>(chart.viewport().xForIndex(p.index)),
            static_cast<float>(chart.viewport().yForPrice(p.price))};
}

double segmentDistance(ImVec2 p, ImVec2 a, ImVec2 b)
{
    const double dx = b.x - a.x, dy = b.y - a.y;
    const double len2 = dx * dx + dy * dy;
    const double t = len2 > 1e-8 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2, 0.0, 1.0) : 0.0;
    return std::hypot(p.x - (a.x + static_cast<float>(t * dx)),
                      p.y - (a.y + static_cast<float>(t * dy)));
}

double rectEdgeDistance(ImVec2 p, ImVec2 a, ImVec2 b)
{
    const float left = std::min(a.x, b.x), right = std::max(a.x, b.x);
    const float top = std::min(a.y, b.y), bottom = std::max(a.y, b.y);
    return std::min({segmentDistance(p, {left, top}, {right, top}),
                     segmentDistance(p, {right, top}, {right, bottom}),
                     segmentDistance(p, {right, bottom}, {left, bottom}),
                     segmentDistance(p, {left, bottom}, {left, top})});
}

std::pair<ImVec2, ImVec2> lineSpan(ImVec2 a, ImVec2 b, const Rect& plot, SegmentMode mode)
{
    if (mode == SegmentMode::Segment) return {a, b};
    const double dx = b.x - a.x, dy = b.y - a.y;
    if (std::abs(dx) + std::abs(dy) < 1e-6) return {a, b};
    std::vector<double> intersections;
    const auto add = [&](double t) {
        const double x = a.x + t * dx, y = a.y + t * dy;
        if (x >= plot.x - 1 && x <= plot.right() + 1 && y >= plot.y - 1 && y <= plot.bottom() + 1)
            intersections.push_back(t);
    };
    if (std::abs(dx) > 1e-9) { add((plot.x - a.x) / dx); add((plot.right() - a.x) / dx); }
    if (std::abs(dy) > 1e-9) { add((plot.y - a.y) / dy); add((plot.bottom() - a.y) / dy); }
    double tMin = 0.0, tMax = 0.0;
    if (mode == SegmentMode::Extended) {
        if (intersections.size() < 2) return {a, b};
        const auto [lo, hi] = std::minmax_element(intersections.begin(), intersections.end()); tMin = *lo; tMax = *hi;
    } else {
        tMin = 0.0; tMax = 0.0;
        for (double t : intersections) if (t >= 0.0) tMax = std::max(tMax, t);
    }
    return {{static_cast<float>(a.x + tMin * dx), static_cast<float>(a.y + tMin * dy)},
            {static_cast<float>(a.x + tMax * dx), static_cast<float>(a.y + tMax * dy)}};
}

} // namespace

SegmentDrawing::SegmentDrawing(ToolPoint first, ToolPoint second, Color color, std::string label, SegmentMode mode)
    : Drawing(color), m_first(first), m_second(second), m_label(std::move(label)), m_mode(mode) {}

void SegmentDrawing::draw(ImDrawList* dl, const Chart& chart, const ChartLayout& layout) const
{
    const auto [a, b] = lineSpan(screenPoint(m_first, chart), screenPoint(m_second, chart), layout.plot, m_mode);
    dl->AddLine(a, b, color32(color), width);
    if (m_mode == SegmentMode::Segment) {
        dl->AddCircleFilled(a, 3.0f, color32(color));
        dl->AddCircleFilled(b, 3.0f, color32(color));
    }
    if (!m_label.empty()) dl->AddText({b.x + 7.0f, b.y - 16.0f}, color32(color), m_label.c_str());
}

double SegmentDrawing::hitDistance(ImVec2 p, const Chart& chart) const
{
    const auto [a, b] = lineSpan(screenPoint(m_first, chart), screenPoint(m_second, chart), chart.viewport().plotRect(), m_mode);
    return segmentDistance(p, a, b);
}

HorizontalDrawing::HorizontalDrawing(double price, Color c, bool ray, double startIndex)
    : Drawing(c), m_price(price), m_ray(ray), m_startIndex(startIndex) {}
void HorizontalDrawing::draw(ImDrawList* dl, const Chart& chart, const ChartLayout& layout) const
{
    const float y = static_cast<float>(chart.viewport().yForPrice(m_price));
    const float left = m_ray ? std::clamp(static_cast<float>(chart.viewport().xForIndex(m_startIndex)), static_cast<float>(layout.plot.x), static_cast<float>(layout.plot.right())) : static_cast<float>(layout.plot.x);
    dl->AddLine({left, y}, {static_cast<float>(layout.plot.right()), y}, color32(color), width);
}
double HorizontalDrawing::hitDistance(ImVec2 p, const Chart& chart) const
{
    const double xStart = m_ray ? chart.viewport().xForIndex(m_startIndex) : chart.viewport().plotRect().x;
    if (m_ray && p.x < xStart) return 1e9;
    return std::abs(p.y - chart.viewport().yForPrice(m_price));
}

VerticalDrawing::VerticalDrawing(double index, Color c) : Drawing(c), m_index(index) {}
void VerticalDrawing::draw(ImDrawList* dl, const Chart& chart, const ChartLayout& layout) const
{
    const float x = static_cast<float>(chart.viewport().xForIndex(m_index));
    dl->AddLine({x, static_cast<float>(layout.plot.y)}, {x, static_cast<float>(layout.plot.bottom())}, color32(color), width);
}
double VerticalDrawing::hitDistance(ImVec2 p, const Chart& chart) const
{ return std::abs(p.x - chart.viewport().xForIndex(m_index)); }

namespace {
constexpr std::array<float, 9> kFibLevels{0.0f, 0.236f, 0.382f, 0.5f, 0.618f, 0.786f, 1.0f, 1.272f, 1.618f};
constexpr std::array<Color, 9> kFibColors{{
    {0.91f, 0.38f, 0.39f, 1.0f}, {0.95f, 0.60f, 0.35f, 1.0f}, {0.88f, 0.76f, 0.36f, 1.0f},
    {0.43f, 0.73f, 0.50f, 1.0f}, {0.33f, 0.68f, 0.76f, 1.0f}, {0.39f, 0.54f, 0.83f, 1.0f},
    {0.63f, 0.47f, 0.78f, 1.0f}, {0.75f, 0.51f, 0.67f, 1.0f}, {0.83f, 0.43f, 0.47f, 1.0f}
}};
}

FibonacciDrawing::FibonacciDrawing(ToolPoint first, ToolPoint second, Color c)
    : Drawing(c), m_first(first), m_second(second), m_levelColors(kFibColors)
{ m_enabled.fill(true); }
void FibonacciDrawing::draw(ImDrawList* dl, const Chart& chart, const ChartLayout& layout) const
{
    const double delta = m_second.price - m_first.price;
    const float x1 = static_cast<float>(chart.viewport().xForIndex(std::min(m_first.index, m_second.index)));
    const float x2 = static_cast<float>(chart.viewport().xForIndex(std::max(m_first.index, m_second.index)));
    for (std::size_t i = 0; i < kFibLevels.size(); ++i) {
        if (!m_enabled[i]) continue;
        const double price = m_first.price + delta * kFibLevels[i];
        const float y = static_cast<float>(chart.viewport().yForPrice(price));
        dl->AddLine({std::max(x1, static_cast<float>(layout.plot.x)), y},
                    {std::min(x2, static_cast<float>(layout.plot.right())), y}, color32(m_levelColors[i], 225), width);
        char text[20]; std::snprintf(text, sizeof(text), "%.1f%%", kFibLevels[i] * 100.0f);
        dl->AddText({std::min(x2, static_cast<float>(layout.plot.right())) + 4.0f, y - 7.0f}, color32(m_levelColors[i]), text);
    }
}
double FibonacciDrawing::hitDistance(ImVec2 p, const Chart& chart) const
{
    const double firstX = chart.viewport().xForIndex(std::min(m_first.index, m_second.index));
    const double secondX = chart.viewport().xForIndex(std::max(m_first.index, m_second.index));
    // Fibonacci levels are finite horizontal segments. Ignore clicks beyond
    // their anchors so an unrelated click at the same price cannot select it.
    if (p.x < firstX - 6.0 || p.x > secondX + 6.0) return 1e9;
    const double delta = m_second.price - m_first.price;
    double nearest = 1e9;
    for (std::size_t i = 0; i < kFibLevels.size(); ++i) if (m_enabled[i])
        nearest = std::min(nearest, std::abs(p.y - chart.viewport().yForPrice(m_first.price + delta * kFibLevels[i])));
    return nearest;
}
void FibonacciDrawing::setLevelEnabled(std::size_t i, bool enabled) noexcept { if (i < m_enabled.size()) m_enabled[i] = enabled; }
bool FibonacciDrawing::levelEnabled(std::size_t i) const noexcept { return i < m_enabled.size() && m_enabled[i]; }
void FibonacciDrawing::setLevelColor(std::size_t i, Color c) noexcept { if (i < m_levelColors.size()) m_levelColors[i] = c; }
Color FibonacciDrawing::levelColor(std::size_t i) const noexcept { return i < m_levelColors.size() ? m_levelColors[i] : Color{}; }
std::size_t FibonacciDrawing::levelCount() const noexcept { return kFibLevels.size(); }
float FibonacciDrawing::level(std::size_t i) const noexcept { return i < kFibLevels.size() ? kFibLevels[i] : 0.0f; }

RangeDrawing::RangeDrawing(ToolPoint first, ToolPoint second, Color color, bool position)
    : Drawing(color), m_first(first), m_second(second), m_position(position),
      m_stopPrice(position ? first.price - (second.price - first.price) : first.price) {}

void RangeDrawing::draw(ImDrawList* dl, const Chart& chart, const ChartLayout&) const
{
    const ImVec2 a = screenPoint(m_first, chart), b = screenPoint(m_second, chart);
    if (!m_position) {
        dl->AddRectFilled(a, b, color32(color, 24));
        dl->AddRect(a, b, color32(color), 0.0f, 0, width);
        char label[64];
        std::snprintf(label, sizeof(label), "%.2f  |  %.1f bars", std::abs(m_second.price - m_first.price),
                      std::abs(m_second.index - m_first.index));
        dl->AddText({std::min(a.x, b.x) + 5.0f, std::min(a.y, b.y) + 4.0f}, color32(color), label);
        return;
    }

    const bool isLong = m_second.price >= m_first.price;
    const float left = std::min(a.x, b.x), right = std::max(a.x, b.x);
    const float entryY = static_cast<float>(chart.viewport().yForPrice(m_first.price));
    const float targetY = static_cast<float>(chart.viewport().yForPrice(m_second.price));
    const float stopY = static_cast<float>(chart.viewport().yForPrice(m_stopPrice));
    const ImU32 reward = IM_COL32(38, 170, 112, 55), riskColor = IM_COL32(220, 80, 80, 55);
    dl->AddRectFilled({left, std::min(entryY, targetY)}, {right, std::max(entryY, targetY)}, reward);
    dl->AddRectFilled({left, std::min(entryY, stopY)}, {right, std::max(entryY, stopY)}, riskColor);
    dl->AddRect({left, std::min({entryY, targetY, stopY})}, {right, std::max({entryY, targetY, stopY})}, color32(color), 0.0f, 0, width);
    dl->AddLine({left, entryY}, {right, entryY}, color32(color), width);
    char label[64];
    const double risk = std::abs(m_first.price - m_stopPrice);
    const double rewardDistance = std::abs(m_second.price - m_first.price);
    if (risk > 1e-12) {
        const double rewardPerRisk = rewardDistance / risk;
        std::snprintf(label, sizeof(label), "%s | R:R 1:%.2f",
                      isLong ? "Long" : "Short", rewardPerRisk);
    } else {
        std::snprintf(label, sizeof(label), "%s | R:R --", isLong ? "Long" : "Short");
    }
    dl->AddText({left + 5.0f, std::min(entryY, targetY) + 3.0f}, color32(color), label);
}

double RangeDrawing::hitDistance(ImVec2 p, const Chart& chart) const
{
    if (!m_position) return rectEdgeDistance(p, screenPoint(m_first, chart), screenPoint(m_second, chart));
    const float x1 = static_cast<float>(chart.viewport().xForIndex(m_first.index));
    const float x2 = static_cast<float>(chart.viewport().xForIndex(m_second.index));
    const float entry = static_cast<float>(chart.viewport().yForPrice(m_first.price));
    const float target = static_cast<float>(chart.viewport().yForPrice(m_second.price));
    const float stop = static_cast<float>(chart.viewport().yForPrice(m_stopPrice));
    const float left = std::min(x1, x2), right = std::max(x1, x2);
    const float top = std::min({entry, target, stop}), bottom = std::max({entry, target, stop});
    if (p.x >= left && p.x <= right && p.y >= top && p.y <= bottom) return 0.0;
    const ImVec2 a{left, top}, b{right, bottom};
    return rectEdgeDistance(p, a, b);
}

RectangleDrawing::RectangleDrawing(ToolPoint first, ToolPoint second, Color color)
    : Drawing(color), m_first(first), m_second(second) {}

void RectangleDrawing::draw(ImDrawList* dl, const Chart& chart, const ChartLayout&) const
{
    const ImVec2 a = screenPoint(m_first, chart);
    const ImVec2 b = screenPoint(m_second, chart);
    const ImVec2 min{std::min(a.x, b.x), std::min(a.y, b.y)};
    const ImVec2 max{std::max(a.x, b.x), std::max(a.y, b.y)};
    dl->AddRectFilled(min, max, color32(color, 28));
    dl->AddRect(min, max, color32(color), 0.0f, 0, width);
}

double RectangleDrawing::hitDistance(ImVec2 p, const Chart& chart) const
{
    const ImVec2 a = screenPoint(m_first, chart);
    const ImVec2 b = screenPoint(m_second, chart);
    const float left = std::min(a.x, b.x), right = std::max(a.x, b.x);
    const float top = std::min(a.y, b.y), bottom = std::max(a.y, b.y);
    if (p.x >= left && p.x <= right && p.y >= top && p.y <= bottom) return 0.0;
    return rectEdgeDistance(p, a, b);
}

RangeDrawing::PositionHandle RangeDrawing::positionHandleAt(ImVec2 p, const Chart& chart, double radius) const
{
    if (!m_position) return PositionHandle::None;
    const float x = static_cast<float>(chart.viewport().xForIndex(m_second.index));
    const float targetY = static_cast<float>(chart.viewport().yForPrice(m_second.price));
    const float stopY = static_cast<float>(chart.viewport().yForPrice(m_stopPrice));
    const float entryY = static_cast<float>(chart.viewport().yForPrice(m_first.price));
    const auto near = [=](float y) { return std::hypot(p.x - x, p.y - y) <= radius; };
    if (near(targetY)) return PositionHandle::TakeProfit;
    if (near(stopY)) return PositionHandle::StopLoss;
    if (near(entryY)) return PositionHandle::TimeRange;
    return PositionHandle::None;
}

RangeDrawing::PositionHandle RangeDrawing::beginPositionDrag(ImVec2 p, const Chart& chart)
{
    if (!m_position) return PositionHandle::None;
    m_dragHandle = positionHandleAt(p, chart);
    if (m_dragHandle == PositionHandle::None && hitDistance(p, chart) == 0.0)
        m_dragHandle = PositionHandle::Move;
    if (m_dragHandle != PositionHandle::None) {
        m_dragStartPointer = {chart.viewport().indexAtX(p.x), chart.viewport().priceAtY(p.y)};
        m_dragStartFirst = m_first;
        m_dragStartSecond = m_second;
        m_dragStartStop = m_stopPrice;
    }
    return m_dragHandle;
}

void RangeDrawing::updatePositionDrag(ToolPoint pointer)
{
    const double dx = pointer.index - m_dragStartPointer.index;
    const double dp = pointer.price - m_dragStartPointer.price;
    switch (m_dragHandle) {
    case PositionHandle::TakeProfit: m_second.price = pointer.price; break;
    case PositionHandle::StopLoss: m_stopPrice = pointer.price; break;
    case PositionHandle::TimeRange:
        m_second.index = std::max(m_dragStartFirst.index + 0.1, pointer.index);
        break;
    case PositionHandle::Move:
        m_first = {m_dragStartFirst.index + dx, m_dragStartFirst.price + dp};
        m_second = {m_dragStartSecond.index + dx, m_dragStartSecond.price + dp};
        m_stopPrice = m_dragStartStop + dp;
        break;
    case PositionHandle::None: break;
    }
}

void RangeDrawing::drawPositionHandles(ImDrawList* dl, const Chart& chart, bool hovered) const
{
    if (!m_position) return;
    const float x = static_cast<float>(chart.viewport().xForIndex(m_second.index));
    const float ys[] = {static_cast<float>(chart.viewport().yForPrice(m_second.price)),
                        static_cast<float>(chart.viewport().yForPrice(m_stopPrice)),
                        static_cast<float>(chart.viewport().yForPrice(m_first.price))};
    const ImU32 colors[] = {IM_COL32(50, 210, 140, 255), IM_COL32(240, 95, 95, 255),
                            IM_COL32(235, 235, 240, 255)};
    const float radius = hovered ? 6.0f : 4.5f;
    for (int i = 0; i < 3; ++i) {
        dl->AddCircleFilled({x, ys[i]}, radius + 1.5f, IM_COL32(20, 22, 25, 230));
        dl->AddCircleFilled({x, ys[i]}, radius, colors[i]);
        dl->AddCircle({x, ys[i]}, radius + 1.0f, IM_COL32(245, 245, 245, 255), 0, 1.0f);
    }
}

PolylineDrawing::PolylineDrawing(std::vector<ToolPoint> points, Color color)
    : Drawing(color), m_points(std::move(points)) {}

void PolylineDrawing::draw(ImDrawList* dl, const Chart& chart, const ChartLayout&) const
{
    if (m_points.size() < 2) return;
    std::vector<ImVec2> points;
    points.reserve(m_points.size());
    for (const ToolPoint& p : m_points) points.push_back(screenPoint(p, chart));
    dl->AddPolyline(points.data(), static_cast<int>(points.size()), color32(color), ImDrawFlags_None, width);
}

double PolylineDrawing::hitDistance(ImVec2 p, const Chart& chart) const
{
    double nearest = 1e9;
    for (std::size_t i = 1; i < m_points.size(); ++i)
        nearest = std::min(nearest, segmentDistance(p, screenPoint(m_points[i - 1], chart), screenPoint(m_points[i], chart)));
    return nearest;
}

LabelDrawing::LabelDrawing(ToolPoint anchor, std::string text, Color color, bool flag)
    : Drawing(color), m_anchor(anchor), m_text(std::move(text)), m_flag(flag) {}

void LabelDrawing::draw(ImDrawList* dl, const Chart& chart, const ChartLayout&) const
{
    const ImVec2 p = screenPoint(m_anchor, chart);
    if (m_flag) {
        dl->AddLine(p, {p.x, p.y - 21.0f}, color32(color), width);
        const ImVec2 shape[] = {p, {p.x + 16.0f, p.y - 19.0f}, {p.x + 11.0f, p.y - 13.0f}, {p.x, p.y - 13.0f}};
        dl->AddConvexPolyFilled(shape, 4, color32(color));
    } else {
        dl->AddRectFilled({p.x, p.y - 1.0f}, {p.x + 90.0f, p.y + 22.0f}, IM_COL32(18, 20, 23, 220), 3.0f);
        dl->AddText({p.x + 5.0f, p.y + 2.0f}, color32(color), m_text.c_str());
    }
}

double LabelDrawing::hitDistance(ImVec2 p, const Chart& chart) const
{
    const ImVec2 a = screenPoint(m_anchor, chart);
    return std::hypot(p.x - a.x, p.y - (m_flag ? a.y - 12.0f : a.y + 10.0f));
}

AnchoredVwapDrawing::AnchoredVwapDrawing(ToolPoint anchor, const CandleSeries& series, Color color)
    : Drawing(color), m_anchor(anchor)
{
    if (series.empty()) return;
    const std::size_t first = static_cast<std::size_t>(std::clamp(std::llround(anchor.index), 0LL,
        static_cast<long long>(series.size() - 1)));
    double pv = 0.0, volume = 0.0;
    m_points.reserve(series.size() - first);
    for (std::size_t i = first; i < series.size(); ++i) {
        const Candle& candle = series[i];
        const double typical = (candle.high + candle.low + candle.close) / 3.0;
        pv += typical * candle.volume; volume += candle.volume;
        if (volume > 0.0) m_points.push_back({static_cast<double>(i), pv / volume});
    }
}
void AnchoredVwapDrawing::draw(ImDrawList* dl, const Chart& chart, const ChartLayout&) const
{
    const auto [visibleFirst, visibleLast] = chart.viewport().visibleBaseRange(chart.series().size());
    std::vector<ImVec2> points;
    const auto first = std::lower_bound(m_points.begin(), m_points.end(), static_cast<double>(visibleFirst),
        [](const ToolPoint& point, double index) { return point.index < index; });
    const auto last = std::upper_bound(first, m_points.end(), static_cast<double>(visibleLast),
        [](double index, const ToolPoint& point) { return index < point.index; });
    points.reserve(static_cast<std::size_t>(std::distance(first, last)));
    for (auto it = first; it != last; ++it) {
        const ToolPoint& p = *it;
        points.push_back({static_cast<float>(chart.viewport().xForIndex(p.index)),
                          static_cast<float>(chart.viewport().yForPrice(p.price))});
    }
    if (points.size() >= 2) dl->AddPolyline(points.data(), static_cast<int>(points.size()), color32(color), ImDrawFlags_None, width);
}
double AnchoredVwapDrawing::hitDistance(ImVec2 p, const Chart& chart) const
{
    double nearest = 1e9;
    for (std::size_t i = 1; i < m_points.size(); ++i)
        nearest = std::min(nearest, segmentDistance(p, screenPoint(m_points[i - 1], chart), screenPoint(m_points[i], chart)));
    return nearest;
}

VolumeProfileDrawing::VolumeProfileDrawing(ToolPoint first, ToolPoint second, const CandleSeries& series)
    : Drawing({0.36f, 0.54f, 0.72f, 1.0f}),
      m_minPrice(std::numeric_limits<double>::max()), m_maxPrice(std::numeric_limits<double>::lowest())
{
    if (series.empty()) return;
    const long long lastIndex = static_cast<long long>(series.size() - 1);
    const auto lo = static_cast<std::size_t>(std::clamp(std::llround(std::min(first.index, second.index)), 0LL, lastIndex));
    const auto hi = static_cast<std::size_t>(std::clamp(std::llround(std::max(first.index, second.index)), 0LL, lastIndex));
    m_firstIndex = static_cast<double>(lo);
    m_lastIndex = static_cast<double>(hi);
    m_firstTime = series[lo].openTime;
    m_lastTime = series[hi].openTime;
    m_timeAnchored = true;
    for (std::size_t i = lo; i <= hi; ++i) {
        m_minPrice = std::min(m_minPrice, series[i].low);
        m_maxPrice = std::max(m_maxPrice, series[i].high);
    }
    if (!(m_maxPrice > m_minPrice)) { m_minPrice -= 0.5; m_maxPrice += 0.5; }
    m_sourceCandles.reserve(hi - lo + 1);
    for (std::size_t i = lo; i <= hi; ++i) m_sourceCandles.push_back(series[i]);
    rebuildRows();
}

VolumeProfileDrawing::VolumeProfileDrawing(ToolPoint first, ToolPoint second,
                                           const PriceLevelAggregate& levels,
                                           const CandleSeries* anchorSeries)
    : Drawing({0.36f, 0.54f, 0.72f, 1.0f}), m_firstIndex(std::min(first.index, second.index)),
      m_lastIndex(std::max(first.index, second.index)),
      m_minPrice(std::numeric_limits<double>::max()), m_maxPrice(std::numeric_limits<double>::lowest())
{
    if (anchorSeries && !anchorSeries->empty()) {
        const auto hi = static_cast<std::size_t>(std::clamp(std::llround(std::max(first.index, second.index)),
            0LL, static_cast<long long>(anchorSeries->size() - 1)));
        const auto lo = static_cast<std::size_t>(std::clamp(std::llround(std::min(first.index, second.index)),
            0LL, static_cast<long long>(anchorSeries->size() - 1)));
        m_firstTime = (*anchorSeries)[lo].openTime;
        m_lastTime = (*anchorSeries)[hi].openTime;
        m_timeAnchored = true;
    }
    const auto priceLevels = levels.levels();
    if (priceLevels.empty()) return;
    for (const auto& level : priceLevels) {
        const double price = static_cast<double>(level.priceTicks) * levels.tickSize();
        m_minPrice = std::min(m_minPrice, price);
        m_maxPrice = std::max(m_maxPrice, price);
    }
    if (!(m_maxPrice > m_minPrice)) {
        m_minPrice -= levels.tickSize() * 0.5;
        m_maxPrice += levels.tickSize() * 0.5;
    }
    m_sourceLevels = std::move(priceLevels);
    m_sourceTickSize = levels.tickSize();
    rebuildRows();
}

void VolumeProfileDrawing::setRowCount(int rows)
{
    const std::size_t next = static_cast<std::size_t>(std::clamp(rows, 4, 128));
    if (next == m_rowCount) return;
    m_rowCount = next;
    rebuildRows();
}

void VolumeProfileDrawing::setBarHeight(int value)
{
    m_barHeight = std::clamp(value, 1, 16);
    setRowCount(128 / m_barHeight);
}

void VolumeProfileDrawing::rebuildRows()
{
    m_up.assign(m_rowCount, 0.0);
    m_down.assign(m_rowCount, 0.0);
    m_unknown.assign(m_rowCount, 0.0);
    m_delta.assign(m_rowCount, 0.0);
    m_maxTotal = 0.0;
    m_maxAbsDelta = 0.0;
    m_poc = m_vaLow = m_vaHigh = 0;
    if (!(m_maxPrice > m_minPrice)) return;
    const double rowHeight = (m_maxPrice - m_minPrice) / static_cast<double>(m_rowCount);
    const auto rowOf = [&](double price) {
        return static_cast<std::size_t>(std::clamp((price - m_minPrice) / rowHeight,
            0.0, static_cast<double>(m_rowCount - 1)));
    };
    if (!m_sourceLevels.empty()) {
        for (const auto& level : m_sourceLevels) {
            const std::size_t row = rowOf(static_cast<double>(level.priceTicks) * m_sourceTickSize);
            m_up[row] += level.buyVolume;
            m_down[row] += level.sellVolume;
            m_unknown[row] += level.unknownVolume;
            m_delta[row] += level.delta();
        }
    } else {
        for (const Candle& candle : m_sourceCandles) {
            if (candle.volume <= 0.0) continue;
            auto& side = candle.bullish() ? m_up : m_down;
            const double candleRange = candle.high - candle.low;
            if (candleRange < 1e-12) { side[rowOf(candle.close)] += candle.volume; continue; }
            const std::size_t first = rowOf(candle.low), last = rowOf(candle.high);
            const double volumePerPrice = candle.volume / candleRange;
            for (std::size_t row = first; row <= last; ++row) {
                const double rowLow = m_minPrice + rowHeight * static_cast<double>(row);
                const double overlap = std::max(0.0, std::min(candle.high, rowLow + rowHeight) -
                                                      std::max(candle.low, rowLow));
                side[row] += volumePerPrice * overlap;
            }
        }
        for (std::size_t row = 0; row < m_rowCount; ++row)
            m_delta[row] = m_up[row] - m_down[row];
    }
    double total = 0.0;
    for (std::size_t row = 0; row < m_rowCount; ++row) {
        const double rowTotal = m_up[row] + m_down[row] + m_unknown[row];
        total += rowTotal;
        m_maxAbsDelta = std::max(m_maxAbsDelta, std::abs(m_delta[row]));
        if (rowTotal > m_maxTotal) { m_maxTotal = rowTotal; m_poc = row; }
    }
    if (m_maxTotal <= 0.0) return;
    m_vaLow = m_vaHigh = m_poc;
    double covered = m_maxTotal;
    while (covered < total * 0.70) {
        const double below = m_vaLow > 0 ? m_up[m_vaLow - 1] + m_down[m_vaLow - 1] + m_unknown[m_vaLow - 1] : -1.0;
        const double above = m_vaHigh + 1 < m_rowCount ? m_up[m_vaHigh + 1] + m_down[m_vaHigh + 1] + m_unknown[m_vaHigh + 1] : -1.0;
        if (below < 0.0 && above < 0.0) break;
        if (above >= below) { ++m_vaHigh; covered += m_up[m_vaHigh] + m_down[m_vaHigh] + m_unknown[m_vaHigh]; }
        else { --m_vaLow; covered += m_up[m_vaLow] + m_down[m_vaLow] + m_unknown[m_vaLow]; }
    }
}

void VolumeProfileDrawing::draw(ImDrawList* dl, const Chart& chart, const ChartLayout&) const
{
    if (m_maxTotal <= 0.0) return;
    double firstIndex = m_firstIndex, lastIndex = m_lastIndex;
    const auto& series = chart.series();
    if (m_timeAnchored && !series.empty()) {
        const auto locate = [&](TimestampNs t) {
            const auto it = std::lower_bound(series.candles().begin(), series.candles().end(), t,
                [](const Candle& c, TimestampNs value) { return c.openTime < value; });
            if (it == series.candles().end()) return static_cast<double>(series.size() - 1);
            return static_cast<double>(it - series.candles().begin());
        };
        firstIndex = locate(m_firstTime);
        lastIndex = locate(m_lastTime);
    }
    const ImVec2 topLeft = screenPoint({firstIndex - 0.5, m_maxPrice}, chart);
    const ImVec2 bottomRight = screenPoint({lastIndex + 0.5, m_minPrice}, chart);
    const float rangeWidth = std::max(bottomRight.x - topLeft.x, 1.0f);
    const float profileWidth = std::min(rangeWidth * 0.13f, 110.0f);
    const float deltaWidth = profileWidth;
    const float profileX = topLeft.x;
    const double rowHeight = (m_maxPrice - m_minPrice) / static_cast<double>(m_rowCount);
    const ImU32 positiveDelta = color32(m_positiveDeltaColor, 220);
    const ImU32 negativeDelta = color32(m_negativeDeltaColor, 220);

    dl->AddRectFilled(topLeft, bottomRight, color32(color, 10));
    dl->AddRect(topLeft, bottomRight, color32(color, 70));
    for (std::size_t row = 0; row < m_rowCount; ++row) {
        const double fullTotal = m_up[row] + m_down[row] + m_unknown[row];
        if (fullTotal <= 0.0) continue;
        const float rowTop = static_cast<float>(chart.viewport().yForPrice(m_minPrice + rowHeight * static_cast<double>(row + 1)));
        const float rowBottom = static_cast<float>(chart.viewport().yForPrice(m_minPrice + rowHeight * static_cast<double>(row)));
        const float yTop = rowTop + 0.5f;
        const float yBottom = rowBottom - 0.5f;
        const float deltaBarWidth = m_maxAbsDelta > 0.0
            ? deltaWidth * static_cast<float>(std::abs(m_delta[row]) / m_maxAbsDelta) : 0.0f;
        const float deltaStart = profileX - deltaBarWidth;
        const float totalEnd = profileX + profileWidth * static_cast<float>(fullTotal / m_maxTotal);
        const int alpha = row >= m_vaLow && row <= m_vaHigh ? 190 : 95;
        if (showDelta && deltaBarWidth > 0.0f) {
            const ImU32 deltaColor = m_delta[row] >= 0.0 ? positiveDelta : negativeDelta;
            dl->AddRectFilled({deltaStart, yTop}, {profileX, yBottom}, deltaColor);
        }
        if (showVolume) {
            dl->AddRectFilled({profileX, yTop}, {totalEnd, yBottom}, color32(m_totalVolumeColor, alpha));
        }
    }
    const auto drawLevel = [&](std::size_t row, ImU32 col, float thickness) {
        const float y = static_cast<float>(chart.viewport().yForPrice(m_minPrice + rowHeight * (static_cast<double>(row) + 0.5)));
        dl->AddLine({topLeft.x - deltaWidth, y}, {std::max(bottomRight.x, profileX + profileWidth), y}, col, thickness);
        return y;
    };
    const float pocY = static_cast<float>(chart.viewport().yForPrice(m_minPrice + rowHeight * (static_cast<double>(m_poc) + 0.5)));
    const float vahY = static_cast<float>(chart.viewport().yForPrice(m_minPrice + rowHeight * (static_cast<double>(m_vaHigh) + 0.5)));
    const float valY = static_cast<float>(chart.viewport().yForPrice(m_minPrice + rowHeight * (static_cast<double>(m_vaLow) + 0.5)));
    if (showPoc) drawLevel(m_poc, color32(m_pocColor, 235), std::max(1.2f, width));
    if (showVah) drawLevel(m_vaHigh, color32(m_valueAreaColor, 205), 1.0f);
    if (showVal) drawLevel(m_vaLow, color32(m_valueAreaColor, 205), 1.0f);
    const ImVec2 textPos{std::max(bottomRight.x, profileX + profileWidth) + 3.0f, pocY - ImGui::GetFontSize() * 0.5f};
    if (showPoc) dl->AddText(textPos, color32(m_pocColor), "POC");
    if (showVah) dl->AddText({textPos.x, vahY - ImGui::GetFontSize() * 0.5f}, color32(m_valueAreaColor), "VAH");
    if (showVal) dl->AddText({textPos.x, valY - ImGui::GetFontSize() * 0.5f}, color32(m_valueAreaColor), "VAL");
}
double VolumeProfileDrawing::hitDistance(ImVec2 p, const Chart& chart) const
{
    double firstIndex = m_firstIndex, lastIndex = m_lastIndex;
    const auto& series = chart.series();
    if (m_timeAnchored && !series.empty()) {
        const auto locate = [&](TimestampNs t) {
            const auto it = std::lower_bound(series.candles().begin(), series.candles().end(), t,
                [](const Candle& c, TimestampNs value) { return c.openTime < value; });
            return it == series.candles().end() ? static_cast<double>(series.size() - 1)
                                                : static_cast<double>(it - series.candles().begin());
        };
        firstIndex = locate(m_firstTime);
        lastIndex = locate(m_lastTime);
    }
    const ImVec2 topLeft = screenPoint({firstIndex - 0.5, m_maxPrice}, chart);
    const ImVec2 bottomRight = screenPoint({lastIndex + 0.5, m_minPrice}, chart);
    if (p.x >= topLeft.x && p.x <= bottomRight.x && p.y >= topLeft.y && p.y <= bottomRight.y) return 0.0;
    return rectEdgeDistance(p, topLeft, bottomRight);
}

FixedRangeTimeProfileDrawing::FixedRangeTimeProfileDrawing(ToolPoint first, ToolPoint second,
                                                           const CandleSeries& series,
                                                           MarketProfile::BuildResult profile,
                                                           const MarketProfileView& settings)
    : Drawing(settings.marketProfileHighColor()), m_rows(std::move(profile.rows)),
      m_poc(profile.poc), m_vah(profile.vah), m_val(profile.val),
      m_ibHigh(profile.ibHigh), m_ibLow(profile.ibLow), m_open(profile.open),
      m_mid(profile.mid), m_last(profile.last),
      m_lowColor(settings.marketProfileLowColor()), m_highColor(settings.marketProfileHighColor()),
      m_pocColor(settings.marketProfilePocColor()), m_valueAreaColor(settings.marketProfileValueAreaColor()),
      m_markerColor(settings.marketProfileMarkerColor()), m_width(settings.marketProfileWidth()),
      m_snapLeft(settings.marketProfileSnapLeft()), m_showLetters(settings.marketProfileShowLetters()),
      m_showSinglePrints(settings.marketProfileShowSinglePrints()), m_showPoc(settings.marketProfileShowPoc()),
      m_showValueArea(settings.marketProfileShowValueArea()), m_showInitialBalance(settings.marketProfileShowInitialBalance()),
      m_showOpenMidCurrent(settings.marketProfileShowOpenMidCurrent()), m_showVolumeProfile(settings.marketProfileShowVolumeProfile())
{
    if (series.empty()) return;
    const auto last = static_cast<long long>(series.size() - 1);
    const auto lo = static_cast<std::size_t>(std::clamp(std::llround(std::min(first.index, second.index)), 0LL, last));
    const auto hi = static_cast<std::size_t>(std::clamp(std::llround(std::max(first.index, second.index)), 0LL, last));
    m_firstIndex = static_cast<double>(lo);
    m_lastIndex = static_cast<double>(hi);
    m_firstTime = series[lo].openTime;
    m_lastTime = series[hi].openTime;
    m_minPrice = std::numeric_limits<double>::max();
    m_maxPrice = std::numeric_limits<double>::lowest();
    for (const auto& row : m_rows) { m_minPrice = std::min(m_minPrice, row.lowPrice); m_maxPrice = std::max(m_maxPrice, row.highPrice); }
}

void FixedRangeTimeProfileDrawing::draw(ImDrawList* dl, const Chart& chart, const ChartLayout& layout) const
{
    if (dl == nullptr || m_rows.empty() || chart.series().empty()) return;
    const auto locate = [&](TimestampNs time) {
        const auto& candles = chart.series().candles();
        const auto it = std::lower_bound(candles.begin(), candles.end(), time,
            [](const Candle& candle, TimestampNs value) { return candle.openTime < value; });
        return it == candles.end() ? static_cast<double>(candles.size() - 1)
                                   : static_cast<double>(it - candles.begin());
    };
    double first = m_firstIndex, last = m_lastIndex;
    if (!chart.series().empty()) { first = locate(m_firstTime); last = locate(m_lastTime); }
    const float left = static_cast<float>(chart.viewport().xForIndex(first - 0.5));
    const float right = static_cast<float>(chart.viewport().xForIndex(last + 0.5));
    drawMarketProfile(dl, chart, layout, *this, left, right, true);
}

double FixedRangeTimeProfileDrawing::hitDistance(ImVec2 p, const Chart& chart) const
{
    if (m_rows.empty() || chart.series().empty()) return 1e9;
    const auto locate = [&](TimestampNs time) {
        const auto& candles = chart.series().candles();
        const auto it = std::lower_bound(candles.begin(), candles.end(), time,
            [](const Candle& candle, TimestampNs value) { return candle.openTime < value; });
        return it == candles.end() ? static_cast<double>(candles.size() - 1)
                                   : static_cast<double>(it - candles.begin());
    };
    const ImVec2 a = screenPoint({locate(m_firstTime) - 0.5, m_maxPrice}, chart);
    const ImVec2 b = screenPoint({locate(m_lastTime) + 0.5, m_minPrice}, chart);
    if (p.x >= a.x && p.x <= b.x && p.y >= a.y && p.y <= b.y) return 0.0;
    return rectEdgeDistance(p, a, b);
}

} // namespace vc::tools
