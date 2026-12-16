#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>

#include "core/Config.h"
#include "utils/Rect.h"

namespace vc {

// Owns the chart's camera: horizontal (candle index) and vertical (price)
// transforms, plus the auto-scaling state. All coordinate conversions live
// here so renderers and UI never duplicate them.
class ChartViewport {
public:
    explicit ChartViewport(const ChartViewConfig& config);

    void setPlotRect(const Rect& plotRect);
    [[nodiscard]] const Rect& plotRect() const noexcept { return m_plotRect; }

    [[nodiscard]] double leftIndex() const noexcept { return m_leftIndex; }
    [[nodiscard]] double pixelsPerCandle() const noexcept { return m_pixelsPerCandle; }
    [[nodiscard]] double visibleCandles() const noexcept;
    [[nodiscard]] double priceMin() const noexcept { return m_priceMin; }
    [[nodiscard]] double priceMax() const noexcept { return m_priceMax; }
    [[nodiscard]] bool autoScale() const noexcept { return m_autoScale; }
    [[nodiscard]] bool followLatest() const noexcept { return m_followLatest; }
    [[nodiscard]] std::uint64_t revision() const noexcept { return m_revision; }

    [[nodiscard]] double xForIndex(double index) const noexcept;
    [[nodiscard]] double indexAtX(double x) const noexcept;
    [[nodiscard]] double yForPrice(double price) const noexcept;
    [[nodiscard]] double priceAtY(double y) const noexcept;

    // Inclusive range of base candle indices that can be visible. The range is
    // padded by one candle on each side to avoid pop-in at the edges.
    [[nodiscard]] std::pair<std::size_t, std::size_t> visibleBaseRange(std::size_t dataCount) const noexcept;

    void onDataChanged(std::size_t dataCount);
    void onEviction(std::size_t evicted, std::size_t dataCount);
    void setAutoScaleRange(double low, double high);

    void zoomTimeAt(double x, double factor);
    void zoomPriceAt(double y, double factor);
    void panTime(double deltaX);
    void panPrice(double deltaY);

    void resetView(std::size_t dataCount);
    void resetPriceScale();

private:
    void initializeView();
    void alignRight();
    void clampScroll();
    [[nodiscard]] double marginCandles() const noexcept;
    [[nodiscard]] double maxLeftIndex() const noexcept;
    void bumpRevision() noexcept { ++m_revision; }

    ChartViewConfig m_config;
    Rect m_plotRect;
    std::size_t m_dataCount = 0;
    double m_leftIndex = 0.0;
    double m_pixelsPerCandle = 10.0;
    double m_priceMin = 0.0;
    double m_priceMax = 1.0;
    bool m_autoScale = true;
    bool m_followLatest = true;
    bool m_initialized = false;
    std::uint64_t m_revision = 0;
};

} // namespace vc
