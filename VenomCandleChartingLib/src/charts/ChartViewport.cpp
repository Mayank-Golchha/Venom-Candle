#include "charts/ChartViewport.h"

#include <algorithm>
#include <cmath>

#include "utils/Math.h"

namespace vc {

ChartViewport::ChartViewport(const ChartViewConfig& config)
    : m_config(config)
    , m_pixelsPerCandle(clampValue(10.0, config.minPixelsPerCandle, config.maxPixelsPerCandle))
{
}

double ChartViewport::visibleCandles() const noexcept
{
    if (m_plotRect.w > 0.0 && m_pixelsPerCandle > 0.0) {
        return m_plotRect.w / m_pixelsPerCandle;
    }
    return m_config.initialVisibleCandles;
}

double ChartViewport::xForIndex(double index) const noexcept
{
    return m_plotRect.x + (index - m_leftIndex) * m_pixelsPerCandle;
}

double ChartViewport::indexAtX(double x) const noexcept
{
    if (m_pixelsPerCandle <= 0.0) {
        return m_leftIndex;
    }
    return m_leftIndex + (x - m_plotRect.x) / m_pixelsPerCandle;
}

double ChartViewport::yForPrice(double price) const noexcept
{
    const double range = std::max(m_priceMax - m_priceMin, 1e-12);
    const double normalized = (price - m_priceMin) / range;
    return m_plotRect.y + (1.0 - normalized) * m_plotRect.h;
}

double ChartViewport::priceAtY(double y) const noexcept
{
    if (m_plotRect.h <= 0.0) {
        return m_priceMin;
    }
    const double range = m_priceMax - m_priceMin;
    return m_priceMax - (y - m_plotRect.y) / m_plotRect.h * range;
}

std::pair<std::size_t, std::size_t> ChartViewport::visibleBaseRange(std::size_t dataCount) const noexcept
{
    if (dataCount == 0) {
        return {0, 0};
    }

    const double firstRaw = std::floor(m_leftIndex) - 1.0;
    const double lastRaw = std::ceil(m_leftIndex + visibleCandles()) + 1.0;

    const std::size_t first = firstRaw <= 0.0 ? 0 : static_cast<std::size_t>(firstRaw);
    std::size_t last = lastRaw <= 0.0 ? 0 : static_cast<std::size_t>(lastRaw);
    last = std::min(last, dataCount - 1);

    if (first >= dataCount) {
        return {dataCount - 1, dataCount - 1};
    }
    return {first, std::max(first, last)};
}

void ChartViewport::setPlotRect(const Rect& plotRect)
{
    if (m_plotRect == plotRect) {
        return;
    }

    m_plotRect = plotRect;
    if (!m_initialized) {
        initializeView();
    } else if (m_followLatest) {
        alignRight();
    } else {
        clampScroll();
    }
    bumpRevision();
}

void ChartViewport::initializeView()
{
    if (m_initialized || m_plotRect.w <= 0.0 || m_dataCount == 0) {
        return;
    }

    m_pixelsPerCandle = clampValue(m_plotRect.w / std::max(m_config.initialVisibleCandles, 1.0),
                                   m_config.minPixelsPerCandle,
                                   m_config.maxPixelsPerCandle);
    m_followLatest = true;
    alignRight();
    m_initialized = true;
}

void ChartViewport::alignRight()
{
    m_leftIndex = (m_dataCount > 0 ? static_cast<double>(m_dataCount - 1) : 0.0)
        + marginCandles() - visibleCandles();
    clampScroll();
}

void ChartViewport::clampScroll()
{
    const double minimum = -0.5;
    const double maximum = maxLeftIndex();
    m_leftIndex = clampValue(m_leftIndex, minimum, std::max(minimum, maximum));
}

double ChartViewport::marginCandles() const noexcept
{
    return m_pixelsPerCandle > 0.0 ? m_config.rightMarginPixels / m_pixelsPerCandle : 0.0;
}

double ChartViewport::maxLeftIndex() const noexcept
{
    const double last = m_dataCount > 0 ? static_cast<double>(m_dataCount - 1) : 0.0;
    return last + marginCandles() - visibleCandles();
}

void ChartViewport::onDataChanged(std::size_t dataCount)
{
    m_dataCount = dataCount;
    if (!m_initialized) {
        initializeView();
    } else if (m_followLatest) {
        alignRight();
    } else {
        clampScroll();
    }
    bumpRevision();
}

void ChartViewport::onEviction(std::size_t evicted, std::size_t dataCount)
{
    m_dataCount = dataCount;
    m_leftIndex -= static_cast<double>(evicted);
    if (m_followLatest) {
        alignRight();
    } else {
        clampScroll();
    }
    bumpRevision();
}

void ChartViewport::setAutoScaleRange(double low, double high)
{
    if (!m_autoScale || !std::isfinite(low) || !std::isfinite(high)) {
        return;
    }

    if (high < low) {
        std::swap(low, high);
    }

    double range = high - low;
    if (range < m_config.minPriceRange) {
        const double middle = (low + high) * 0.5;
        const double half = m_config.minPriceRange * 0.5;
        low = middle - half;
        high = middle + half;
        range = high - low;
    }

    const double padding = range * m_config.pricePaddingRatio;
    low -= padding;
    high += padding;

    const double epsilon = 1e-9 * std::max({1.0, std::abs(low), std::abs(high)});
    if (std::abs(low - m_priceMin) <= epsilon && std::abs(high - m_priceMax) <= epsilon) {
        return;
    }

    m_priceMin = low;
    m_priceMax = high;
    bumpRevision();
}

void ChartViewport::zoomTimeAt(double x, double factor)
{
    if (!(factor > 0.0) || !std::isfinite(factor)) {
        return;
    }

    const double newPixelsPerCandle = clampValue(m_pixelsPerCandle * factor,
                                                 m_config.minPixelsPerCandle,
                                                 m_config.maxPixelsPerCandle);
    if (std::abs(newPixelsPerCandle - m_pixelsPerCandle) < 1e-12) {
        return;
    }

    const double anchor = indexAtX(x);
    m_pixelsPerCandle = newPixelsPerCandle;

    // Keep the candle under the cursor pinned. When the new scroll position
    // would pass the right edge, clampScroll() pins the latest candle instead.
    m_leftIndex = anchor - (x - m_plotRect.x) / m_pixelsPerCandle;
    clampScroll();
    m_followLatest = m_leftIndex >= maxLeftIndex() - 1e-9;
    bumpRevision();
}

void ChartViewport::zoomPriceAt(double y, double factor)
{
    if (!(factor > 0.0) || !std::isfinite(factor) || m_plotRect.h <= 0.0) {
        return;
    }

    m_autoScale = false;
    const double range = std::max(m_priceMax - m_priceMin, m_config.minPriceRange);
    const double newRange = std::max(range / factor, m_config.minPriceRange);
    const double anchor = priceAtY(y);
    const double relative = clampValue((y - m_plotRect.y) / m_plotRect.h, 0.0, 1.0);

    m_priceMax = anchor + relative * newRange;
    m_priceMin = m_priceMax - newRange;
    bumpRevision();
}

void ChartViewport::panTime(double deltaX)
{
    if (!std::isfinite(deltaX) || m_pixelsPerCandle <= 0.0) {
        return;
    }

    m_leftIndex -= deltaX / m_pixelsPerCandle;
    clampScroll();
    m_followLatest = m_leftIndex >= maxLeftIndex() - 1e-9;
    bumpRevision();
}

void ChartViewport::panPrice(double deltaY)
{
    if (!std::isfinite(deltaY) || m_plotRect.h <= 0.0) {
        return;
    }

    m_autoScale = false;
    const double range = m_priceMax - m_priceMin;
    // Screen Y increases downward; dragging down (deltaY > 0) should pan
    // the view to show lower prices, so negate the shift.
    const double shift = -deltaY / m_plotRect.h * range;
    m_priceMin += shift;
    m_priceMax += shift;
    bumpRevision();
}

void ChartViewport::resetView(std::size_t dataCount)
{
    m_dataCount = dataCount;
    m_autoScale = true;
    m_followLatest = true;
    if (m_plotRect.w > 0.0) {
        m_pixelsPerCandle = clampValue(m_plotRect.w / std::max(m_config.initialVisibleCandles, 1.0),
                                       m_config.minPixelsPerCandle,
                                       m_config.maxPixelsPerCandle);
        m_initialized = true;
        alignRight();
    }
    bumpRevision();
}

void ChartViewport::resetPriceScale()
{
    m_autoScale = true;
    bumpRevision();
}

} // namespace vc
