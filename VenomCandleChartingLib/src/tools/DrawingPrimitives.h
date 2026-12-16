#pragma once

#include <algorithm>
#include <string>
#include <array>
#include <vector>

#include "tools/Tool.h"
#include "data/CandleSeries.h"
#include "data/PriceLevelAnalytics.h"
#include "indicators/builtin/overlay/MarketProfile.h"

namespace vc::tools {

enum class SegmentMode { Segment, Ray, Extended };

class SegmentDrawing final : public Drawing {
public:
    SegmentDrawing(ToolPoint first, ToolPoint second, Color color, std::string label = {}, SegmentMode mode = SegmentMode::Segment);
    void draw(ImDrawList*, const Chart&, const ChartLayout&) const override;
    [[nodiscard]] double hitDistance(ImVec2, const Chart&) const override;
    [[nodiscard]] ToolPoint firstPoint() const noexcept { return m_first; }
    [[nodiscard]] ToolPoint secondPoint() const noexcept { return m_second; }
private:
    ToolPoint m_first, m_second;
    std::string m_label;
    SegmentMode m_mode;
};

class HorizontalDrawing final : public Drawing {
public:
    HorizontalDrawing(double price, Color color, bool ray = false, double startIndex = 0.0);
    void draw(ImDrawList*, const Chart&, const ChartLayout&) const override;
    [[nodiscard]] double hitDistance(ImVec2, const Chart&) const override;
    [[nodiscard]] double price() const noexcept { return m_price; }
    [[nodiscard]] double startIndex() const noexcept { return m_startIndex; }
    [[nodiscard]] bool isRay() const noexcept { return m_ray; }
private:
    double m_price;
    bool m_ray;
    double m_startIndex;
};

// Vertical line is anchored to a candle index and always spans the visible plot.
class VerticalDrawing final : public Drawing {
public:
    VerticalDrawing(double index, Color color);
    void draw(ImDrawList*, const Chart&, const ChartLayout&) const override;
    [[nodiscard]] double hitDistance(ImVec2, const Chart&) const override;
    [[nodiscard]] double index() const noexcept { return m_index; }
private:
    double m_index;
};

class FibonacciDrawing final : public Drawing {
public:
    FibonacciDrawing(ToolPoint first, ToolPoint second, Color color);
    void draw(ImDrawList*, const Chart&, const ChartLayout&) const override;
    [[nodiscard]] double hitDistance(ImVec2, const Chart&) const override;
    void setLevelEnabled(std::size_t index, bool enabled) noexcept;
    [[nodiscard]] bool levelEnabled(std::size_t index) const noexcept;
    void setLevelColor(std::size_t index, Color color) noexcept;
    [[nodiscard]] Color levelColor(std::size_t index) const noexcept;
    [[nodiscard]] std::size_t levelCount() const noexcept;
    [[nodiscard]] float level(std::size_t index) const noexcept;
    [[nodiscard]] ToolPoint firstPoint() const noexcept { return m_first; }
    [[nodiscard]] ToolPoint secondPoint() const noexcept { return m_second; }
private:
    ToolPoint m_first, m_second;
    std::array<bool, 9> m_enabled{};
    std::array<Color, 9> m_levelColors{};
};

class RangeDrawing final : public Drawing {
public:
    enum class PositionHandle { None, TakeProfit, StopLoss, TimeRange, Move };
    RangeDrawing(ToolPoint first, ToolPoint second, Color color, bool position = false);
    void draw(ImDrawList*, const Chart&, const ChartLayout&) const override;
    [[nodiscard]] double hitDistance(ImVec2, const Chart&) const override;
    [[nodiscard]] PositionHandle positionHandleAt(ImVec2, const Chart&, double radius = 12.0) const;
    [[nodiscard]] PositionHandle beginPositionDrag(ImVec2, const Chart&);
    void updatePositionDrag(ToolPoint pointer);
    void endPositionDrag() noexcept { m_dragHandle = PositionHandle::None; }
    void drawPositionHandles(ImDrawList*, const Chart&, bool hovered) const;
private:
    ToolPoint m_first, m_second;
    bool m_position;
    double m_stopPrice = 0.0;
    PositionHandle m_dragHandle = PositionHandle::None;
    ToolPoint m_dragStartPointer{};
    ToolPoint m_dragStartFirst{}, m_dragStartSecond{};
    double m_dragStartStop = 0.0;
};

class RectangleDrawing final : public Drawing {
public:
    RectangleDrawing(ToolPoint first, ToolPoint second, Color color);
    void draw(ImDrawList*, const Chart&, const ChartLayout&) const override;
    [[nodiscard]] double hitDistance(ImVec2, const Chart&) const override;
    [[nodiscard]] ToolPoint firstPoint() const noexcept { return m_first; }
    [[nodiscard]] ToolPoint secondPoint() const noexcept { return m_second; }
private:
    ToolPoint m_first, m_second;
};

class PolylineDrawing final : public Drawing {
public:
    PolylineDrawing(std::vector<ToolPoint> points, Color color);
    void draw(ImDrawList*, const Chart&, const ChartLayout&) const override;
    [[nodiscard]] double hitDistance(ImVec2, const Chart&) const override;
private:
    std::vector<ToolPoint> m_points;
};

class LabelDrawing final : public Drawing {
public:
    LabelDrawing(ToolPoint anchor, std::string text, Color color, bool flag = false);
    void draw(ImDrawList*, const Chart&, const ChartLayout&) const override;
    [[nodiscard]] double hitDistance(ImVec2, const Chart&) const override;
    [[nodiscard]] ToolPoint anchor() const noexcept { return m_anchor; }
    [[nodiscard]] const std::string& text() const noexcept { return m_text; }
private:
    ToolPoint m_anchor;
    std::string m_text;
    bool m_flag;
};

class AnchoredVwapDrawing final : public Drawing {
public:
    AnchoredVwapDrawing(ToolPoint anchor, const CandleSeries& series,
                        Color color = {0.95f, 0.65f, 0.25f, 1.0f});
    void draw(ImDrawList*, const Chart&, const ChartLayout&) const override;
    [[nodiscard]] double hitDistance(ImVec2, const Chart&) const override;
private:
    ToolPoint m_anchor;
    std::vector<ToolPoint> m_points;
};

class VolumeProfileDrawing final : public Drawing {
public:
    static constexpr std::size_t kRows = 24;
    VolumeProfileDrawing(ToolPoint first, ToolPoint second, const CandleSeries& series);
    VolumeProfileDrawing(ToolPoint first, ToolPoint second, const PriceLevelAggregate& levels,
                         const CandleSeries* anchorSeries = nullptr);
    void draw(ImDrawList*, const Chart&, const ChartLayout&) const override;
    [[nodiscard]] double hitDistance(ImVec2, const Chart&) const override;
    void setRowCount(int rows);
    [[nodiscard]] int rowCount() const noexcept { return static_cast<int>(m_rowCount); }
    void setBarHeight(int value);
    [[nodiscard]] int barHeight() const noexcept { return m_barHeight; }
    void setTotalVolumeColor(Color value) noexcept { m_totalVolumeColor = value; }
    void setBuyColor(Color value) noexcept { m_buyColor = value; }
    void setSellColor(Color value) noexcept { m_sellColor = value; }
    void setPositiveDeltaColor(Color value) noexcept { m_positiveDeltaColor = value; }
    void setNegativeDeltaColor(Color value) noexcept { m_negativeDeltaColor = value; }
    void setPocColor(Color value) noexcept { m_pocColor = value; }
    void setValueAreaColor(Color value) noexcept { m_valueAreaColor = value; }
    [[nodiscard]] Color totalVolumeColor() const noexcept { return m_totalVolumeColor; }
    [[nodiscard]] Color buyColor() const noexcept { return m_buyColor; }
    [[nodiscard]] Color sellColor() const noexcept { return m_sellColor; }
    [[nodiscard]] Color positiveDeltaColor() const noexcept { return m_positiveDeltaColor; }
    [[nodiscard]] Color negativeDeltaColor() const noexcept { return m_negativeDeltaColor; }
    [[nodiscard]] Color pocColor() const noexcept { return m_pocColor; }
    [[nodiscard]] Color valueAreaColor() const noexcept { return m_valueAreaColor; }
    bool showVolume = true;
    bool showDelta = true;
    bool showPoc = true;
    bool showVah = true;
    bool showVal = true;
private:
    double m_firstIndex = 0.0;
    double m_lastIndex = 0.0;
    TimestampNs m_firstTime = 0;
    TimestampNs m_lastTime = 0;
    bool m_timeAnchored = false;
    double m_minPrice = 0.0;
    double m_maxPrice = 0.0;
    double m_maxTotal = 0.0;
    double m_maxAbsDelta = 0.0;
    std::size_t m_poc = 0;
    std::size_t m_vaLow = 0;
    std::size_t m_vaHigh = 0;
    std::size_t m_rowCount = 32;
    int m_barHeight = 4;
    std::vector<double> m_up, m_down, m_unknown, m_delta;
    std::vector<Candle> m_sourceCandles;
    std::vector<PriceLevelVolume> m_sourceLevels;
    double m_sourceTickSize = 0.01;
    Color m_buyColor{0.16f, 0.66f, 0.40f, 1.0f};
    Color m_sellColor{0.88f, 0.28f, 0.28f, 1.0f};
    Color m_positiveDeltaColor{0.18f, 0.72f, 0.42f, 1.0f};
    Color m_negativeDeltaColor{0.88f, 0.30f, 0.25f, 1.0f};
    Color m_totalVolumeColor{0.30f, 0.58f, 0.86f, 1.0f};
    Color m_pocColor{0.95f, 0.75f, 0.20f, 1.0f};
    Color m_valueAreaColor{0.30f, 0.62f, 0.92f, 1.0f};
    void rebuildRows();
};

class FixedRangeTimeProfileDrawing final : public Drawing, public MarketProfileView {
public:
    FixedRangeTimeProfileDrawing(ToolPoint first, ToolPoint second, const CandleSeries& series,
                                 MarketProfile::BuildResult profile, const MarketProfileView& settings);
    void draw(ImDrawList*, const Chart&, const ChartLayout&) const override;
    [[nodiscard]] double hitDistance(ImVec2, const Chart&) const override;
    [[nodiscard]] const std::vector<MarketProfileRow>& marketProfileRows() const noexcept override { return m_rows; }
    [[nodiscard]] Color marketProfileLowColor() const noexcept override { return m_lowColor; }
    [[nodiscard]] Color marketProfileHighColor() const noexcept override { return m_highColor; }
    [[nodiscard]] Color marketProfilePocColor() const noexcept override { return m_pocColor; }
    [[nodiscard]] Color marketProfileValueAreaColor() const noexcept override { return m_valueAreaColor; }
    [[nodiscard]] Color marketProfileMarkerColor() const noexcept override { return m_markerColor; }
    [[nodiscard]] int marketProfileWidth() const noexcept override { return m_width; }
    [[nodiscard]] bool marketProfileSnapLeft() const noexcept override { return m_snapLeft; }
    [[nodiscard]] bool marketProfileShowLetters() const noexcept override { return m_showLetters; }
    [[nodiscard]] bool marketProfileShowSinglePrints() const noexcept override { return m_showSinglePrints; }
    [[nodiscard]] bool marketProfileShowPoc() const noexcept override { return m_showPoc; }
    [[nodiscard]] bool marketProfileShowValueArea() const noexcept override { return m_showValueArea; }
    [[nodiscard]] bool marketProfileShowInitialBalance() const noexcept override { return m_showInitialBalance; }
    [[nodiscard]] bool marketProfileShowOpenMidCurrent() const noexcept override { return m_showOpenMidCurrent; }
    [[nodiscard]] bool marketProfileShowVolumeProfile() const noexcept override { return m_showVolumeProfile; }
    [[nodiscard]] double marketProfilePoc() const noexcept override { return m_poc; }
    [[nodiscard]] double marketProfileVah() const noexcept override { return m_vah; }
    [[nodiscard]] double marketProfileVal() const noexcept override { return m_val; }
    [[nodiscard]] double marketProfileIbHigh() const noexcept override { return m_ibHigh; }
    [[nodiscard]] double marketProfileIbLow() const noexcept override { return m_ibLow; }
    [[nodiscard]] double marketProfileOpen() const noexcept override { return m_open; }
    [[nodiscard]] double marketProfileMid() const noexcept override { return m_mid; }
    [[nodiscard]] double marketProfileLast() const noexcept override { return m_last; }
private:
    double m_firstIndex = 0.0, m_lastIndex = 0.0;
    double m_minPrice = 0.0, m_maxPrice = 0.0;
    TimestampNs m_firstTime = 0, m_lastTime = 0;
    std::vector<MarketProfileRow> m_rows;
    double m_poc = 0.0, m_vah = 0.0, m_val = 0.0;
    double m_ibHigh = 0.0, m_ibLow = 0.0, m_open = 0.0, m_mid = 0.0, m_last = 0.0;
    Color m_lowColor{}, m_highColor{}, m_pocColor{}, m_valueAreaColor{}, m_markerColor{};
    int m_width = 240;
    bool m_snapLeft = true, m_showLetters = true, m_showSinglePrints = true;
    bool m_showPoc = true, m_showValueArea = true, m_showInitialBalance = true;
    bool m_showOpenMidCurrent = false, m_showVolumeProfile = false;
};

} // namespace vc::tools
